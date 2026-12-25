// Textures that leave the memory while nobody looks, and come back. The times are shortened from
// outside; without a place to keep them these tests only show that nothing changes.
#include "check.h"

namespace {

constexpr UINT SIDE = 512;

// Made once for all tests here, and let go by the last.
Target tiny;
P<ID3D11ComputeShader> reader;

void frames(int count) {
    if (!tiny.texture) tiny = target(4, 4, DXGI_FORMAT_R8G8B8A8_UNORM, 1);
    for (int i = 0; i < count; i++) {
        clear(tiny, 0, 0, 0, 0);
        context->Flush();
        Sleep(15);
    }
}

uint32_t shade(UINT x, UINT y, UINT mip) {
    x <<= mip;
    y <<= mip;
    return x / 2 % 256 | y / 2 % 256 << 8 | (x + y) / 4 % 256 << 16 | (255 - x / 4) << 24;
}

std::vector<uint32_t> painted(UINT mip) {
    UINT side = SIDE >> mip;
    std::vector<uint32_t> out(side * side);
    for (UINT y = 0; y < side; y++)
        for (UINT x = 0; x < side; x++) out[y * side + x] = shade(x, y, mip);
    return out;
}

P<ID3D11Texture2D> texture(DXGI_FORMAT format, UINT mips, std::vector<uint32_t>* texels) {
    D3D11_SUBRESOURCE_DATA from[10] = {};
    for (UINT i = 0; i < mips; i++) {
        texels[i] = painted(i);
        from[i] = {texels[i].data(), (SIDE >> i) * 4, 0};
    }
    D3D11_TEXTURE2D_DESC d = {SIDE, SIDE, mips, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    P<ID3D11Texture2D> t;
    if (FAILED(device->CreateTexture2D(&d, from, &t))) FAIL("no texture of format %d", format);
    return t;
}

// What a shader sees at some places, against what was painted there.
void sampled(ID3D11ShaderResourceView* view, UINT mip, int near, const char* when) {
    if (!reader) reader = computeShader("Texture2D<float4> t : register(t0); SamplerState s : register(s0); RWStructuredBuffer<float4> o : register(u0); cbuffer C : register(b0) { uint mip; };"
                                   "[numthreads(16, 16, 1)] void cs(uint3 id : SV_DispatchThreadID) {"
                                   " uint w, h, n; t.GetDimensions(0, w, h, n); uint side = 512u >> mip;"
                                   " o[id.y * 16 + id.x] = t.SampleLevel(s, ((id.xy * 2 + 1) * side / 32 + 0.5) / side, mip); }");
    auto out = buffer(nullptr, 16 * 256, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
    UINT which[4] = {mip};
    auto constants = buffer(which, 16, D3D11_BIND_CONSTANT_BUFFER);
    P<ID3D11UnorderedAccessView> uav;
    OK(device->CreateUnorderedAccessView(out, nullptr, &uav));
    ID3D11UnorderedAccessView* u = uav;
    ID3D11Buffer* c = constants;
    ID3D11SamplerState* plain = nullptr;
    context->CSSetSamplers(0, 1, &plain);
    context->CSSetShader(reader, nullptr, 0);
    context->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
    context->CSSetConstantBuffers(0, 1, &c);
    context->CSSetShaderResources(0, 1, &view);
    context->Dispatch(1, 1, 1);
    ID3D11ShaderResourceView* none = nullptr;
    context->CSSetShaderResources(0, 1, &none);
    auto got = contents<float>(out);
    UINT side = SIDE >> mip;
    int worst = 0;
    for (UINT y = 0; y < 16; y++)
        for (UINT x = 0; x < 16; x++) {
            uint32_t want = shade((x * 2 + 1) * side / 32, (y * 2 + 1) * side / 32, mip);
            for (UINT k = 0; k < 4; k++) worst = std::max(worst, std::abs(int(got[(y * 16 + x) * 4 + k] * 255 + 0.5f) - int(want >> (k * 8) & 255)));
        }
    if (worst > near) FAIL("%s, mip %u: off by %d", when, mip, worst);
}

bool same(const Picture& p, const std::vector<uint32_t>& texels, UINT side) {
    for (UINT y = 0; y < side; y++)
        for (UINT x = 0; x < side; x++)
            if (p.at<uint32_t>(x, y) != texels[y * side + x]) return false;
    return true;
}

}  // namespace

TEST(kept_whole) {
    // Without mips: nothing of it may stay, and it must be there at once.
    std::vector<uint32_t> texels[1];
    auto t = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, texels);
    P<ID3D11ShaderResourceView> view;
    OK(device->CreateShaderResourceView(t, nullptr, &view));
    sampled(view, 0, 6, "at first");  // smaller at once, if it is known from an earlier run
    for (int turn = 0; turn < 3; turn++) {
        frames(60);
        sampled(view, 0, 6, "after a while");
    }
    frames(60);
    CHECK(same(look(t, 0), texels[0], SIDE));
    // Written in part while it is away: the rest is as it was, to the last bit.
    frames(60);
    std::vector<uint32_t> white(64 * 64, 0xFFFFFFFF);
    D3D11_BOX box = {100, 200, 0, 164, 264, 1};
    context->UpdateSubresource(t, 0, &box, white.data(), 256, 0);
    for (UINT y = 200; y < 264; y++) std::fill_n(texels[0].begin() + y * SIDE + 100, 64, 0xFFFFFFFF);
    CHECK(same(look(t, 0), texels[0], SIDE));
    frames(60);
    CHECK(same(look(t, 0), texels[0], SIDE));
}

TEST(kept_mips) {
    std::vector<uint32_t> texels[5];
    auto t = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 5, texels);
    P<ID3D11ShaderResourceView> view;
    OK(device->CreateShaderResourceView(t, nullptr, &view));
    frames(80);
    // What is computed from it stays, so all of it has to be there at once.
    sampled(view, 0, 8, "back");
    sampled(view, 3, 12, "back");
    for (UINT mip = 0; mip < 5; mip++) CHECK(same(look(t, mip), texels[mip], SIDE >> mip));
}

namespace {

// Squares in the largest mip, and nothing but grey in the others: whoever sees grey sees the wrong one.
struct Squares {
    P<ID3D11Texture2D> texture;
    P<ID3D11ShaderResourceView> view;
    P<ID3D11VertexShader> vs;
    P<ID3D11PixelShader> ps;

    void make() {
        std::vector<uint32_t> texels[5];
        D3D11_SUBRESOURCE_DATA from[5] = {};
        for (UINT mip = 0; mip < 5; mip++) {
            UINT side = SIDE >> mip;
            for (UINT i = 0; i < side * side; i++) texels[mip].push_back(0xFF000000 | 0x010101 * (mip ? 120 : (i % side / 8 + i / side / 8) % 2 ? 200 : 40));
            from[mip] = {texels[mip].data(), side * 4, 0};
        }
        D3D11_TEXTURE2D_DESC d = {SIDE, SIDE, 5, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        OK(device->CreateTexture2D(&d, from, &texture));
        OK(device->CreateShaderResourceView(texture, nullptr, &view));
        vs = vertexShader("float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0, 1); }");
        ps = pixelShader("Texture2D t : register(t0); SamplerState s : register(s0);"
                         "float4 ps(float4 p : SV_Position) : SV_Target { return t.SampleLevel(s, p.xy / 64, 0); }");
    }
    void draw(const Target& to, bool look) {
        context->ClearState();
        drawInto(to);
        ID3D11ShaderResourceView* v = look ? static_cast<ID3D11ShaderResourceView*>(view) : nullptr;
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs, nullptr, 0);
        context->PSSetShader(ps, nullptr, 0);
        context->PSSetShaderResources(0, 1, &v);
        context->Draw(3, 0);
    }
    void check(const Target& t, const char* when) {
        context->ClearState();
        auto p = look(t.texture);
        int worst = 0;
        for (UINT y = 0; y < 64; y++)
            for (UINT x = 0; x < 64; x++) worst = std::max(worst, std::abs(int(p.at<uint32_t>(x, y) & 255) - ((x + y) % 2 ? 200 : 40)));
        if (worst > 10) FAIL("%s: off by %d", when, worst);
    }
};

}  // namespace

TEST(kept_drawn) {
    Squares squares;
    squares.make();
    if (!squares.view) return;
    frames(80);
    // Drawn into for the first time, and maybe the last: it must not be blurred.
    auto once = target(64, 64);
    squares.draw(once, true);
    squares.check(once, "drawn once");
    // Drawn again and again: what is blurred for a moment is sharp soon.
    auto often = target(64, 64);
    for (int i = 0; i < 80; i++) {
        squares.draw(often, false);
        frames(1);
    }
    for (int i = 0; i < 40; i++) {
        squares.draw(often, true);
        frames(1);
    }
    squares.check(often, "drawn often");
}

TEST(kept_exact) {
    // Numbers rather than a picture: read one by one, or the nearest, they are what they were.
    std::vector<uint32_t> texels[1];
    auto t = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, texels);
    P<ID3D11ShaderResourceView> view;
    OK(device->CreateShaderResourceView(t, nullptr, &view));
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    P<ID3D11SamplerState> nearest;
    OK(device->CreateSamplerState(&sd, &nearest));
    const char* ways[] = {"t.SampleLevel(s, (at + 0.5) / 512, 0)", "t.Load(int3(at, 0))"};
    for (int turn = 0; turn < 4; turn++) {
        frames(80);
        std::string source = std::string("Texture2D<float4> t : register(t0); SamplerState s : register(s0); RWStructuredBuffer<float4> o : register(u0);"
                                         "[numthreads(16, 16, 1)] void cs(uint3 id : SV_DispatchThreadID) { uint2 at = id.xy * 31 + 5; o[id.y * 16 + id.x] = ") +
                             ways[turn % 2] + "; }";
        auto cs = computeShader(source.c_str());
        auto out = buffer(nullptr, 16 * 256, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
        P<ID3D11UnorderedAccessView> uav;
        OK(device->CreateUnorderedAccessView(out, nullptr, &uav));
        ID3D11UnorderedAccessView* u = uav;
        ID3D11ShaderResourceView* v = view;
        ID3D11SamplerState* s = nearest;
        context->ClearState();
        context->CSSetShader(cs, nullptr, 0);
        context->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
        context->CSSetShaderResources(0, 1, &v);
        context->CSSetSamplers(0, 1, &s);
        context->Dispatch(1, 1, 1);
        context->ClearState();
        auto got = contents<float>(out);
        for (UINT i = 0; i < 256; i++)
            for (UINT k = 0; k < 4; k++) {
                int want = int(shade(i % 16 * 31 + 5, i / 16 * 31 + 5, 0) >> (k * 8) & 255), is = int(got[i * 4 + k] * 255 + 0.5f);
                if (is != want) {
                    FAIL("turn %d, place %u: %d, not %d", turn, i, is, want);
                    return;
                }
            }
    }
}

TEST(kept_copied) {
    // Copied in the middle of a frame, while it is away.
    std::vector<uint32_t> texels[1];
    auto t = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 1, texels);
    Squares squares;
    squares.make();
    if (!squares.view) return;
    for (int turn = 0; turn < 3; turn++) {
        frames(80);
        D3D11_TEXTURE2D_DESC d;
        t->GetDesc(&d);
        P<ID3D11Texture2D> other;
        OK(device->CreateTexture2D(&d, nullptr, &other));
        auto a = target(64, 64), b = target(64, 64);
        squares.draw(a, true);
        context->CopyResource(other, t);
        squares.draw(b, true);
        squares.check(a, "before the copy");
        squares.check(b, "after the copy");
        CHECK(same(look(other, 0), texels[0], SIDE));
    }
}

TEST(kept_refused) {
    // What the chip has not got is no lack of memory: games try the next best then.
    UINT levels = 0;
    device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 16, &levels);
    if (levels) return;
    D3D11_TEXTURE2D_DESC d = {64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {16, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    P<ID3D11Texture2D> t;
    HRESULT hr = device->CreateTexture2D(&d, nullptr, &t);
    if (hr != E_INVALIDARG) FAIL("%08lx", static_cast<unsigned long>(hr));
}

TEST(kept_views) {
    // Seen as other numbers later than it was made smaller.
    std::vector<uint32_t> texels[1];
    auto t = texture(DXGI_FORMAT_R8G8B8A8_TYPELESS, 1, texels);
    D3D11_SHADER_RESOURCE_VIEW_DESC d = {};
    d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    d.Texture2D.MipLevels = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    P<ID3D11ShaderResourceView> fraction, light, whole;
    OK(device->CreateShaderResourceView(t, &d, &fraction));
    frames(80);
    sampled(fraction, 0, 6, "as fractions");
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    OK(device->CreateShaderResourceView(t, &d, &light));
    d.Format = DXGI_FORMAT_R8G8B8A8_UINT;
    OK(device->CreateShaderResourceView(t, &d, &whole));
    auto cs = computeShader("Texture2D<uint4> t : register(t0); RWStructuredBuffer<uint4> o : register(u0);"
                            "[numthreads(1, 1, 1)] void cs() { o[0] = t.Load(int3(300, 200, 0)); }");
    auto out = buffer(nullptr, 16, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
    P<ID3D11UnorderedAccessView> uav;
    OK(device->CreateUnorderedAccessView(out, nullptr, &uav));
    ID3D11UnorderedAccessView* u = uav;
    ID3D11ShaderResourceView* v = whole;
    context->CSSetShader(cs, nullptr, 0);
    context->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
    context->CSSetShaderResources(0, 1, &v);
    context->Dispatch(1, 1, 1);
    auto got = contents<uint32_t>(out);
    uint32_t want = shade(300, 200, 0);
    CHECK(got[0] == (want & 255) && got[1] == (want >> 8 & 255) && got[2] == (want >> 16 & 255) && got[3] == want >> 24);
    frames(60);
    sampled(fraction, 0, 6, "as fractions again");
}

TEST(kept_blocks) {
    // Blocks of one colour each, as games have them. In two arrays, one of them a cube.
    for (UINT layers : {2u, 6u}) {
        std::vector<uint64_t> blocks[6][2];
        D3D11_SUBRESOURCE_DATA from[12] = {};
        for (UINT l = 0; l < layers; l++)
            for (UINT mip = 0; mip < 2; mip++) {
                UINT side = 64u >> mip;
                auto& b = blocks[l][mip];
                for (UINT i = 0; i < side * side; i++) {
                    uint32_t red = i % side * 31 / side, green = l * 10;
                    uint64_t alpha = 200, color = red << 11 | green << 5;
                    b.push_back(alpha | alpha << 8);
                    b.push_back(color | color << 16);
                }
                from[l * 2 + mip].pSysMem = b.data();
                from[l * 2 + mip].SysMemPitch = side * 16;
            }
        D3D11_TEXTURE2D_DESC d = {256, 256, 2, layers, DXGI_FORMAT_BC3_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0,
                                  layers == 6 ? UINT(D3D11_RESOURCE_MISC_TEXTURECUBE) : 0};
        P<ID3D11Texture2D> t;
        OK(device->CreateTexture2D(&d, from, &t));
        P<ID3D11ShaderResourceView> view;
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = d.Format;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        sd.Texture2DArray = {0, 2, 0, layers};
        OK(device->CreateShaderResourceView(t, &sd, &view));
        auto cs = computeShader("Texture2DArray<float4> t : register(t0); SamplerState s : register(s0); RWStructuredBuffer<float4> o : register(u0);"
                                "[numthreads(6, 1, 1)] void cs(uint3 id : SV_DispatchThreadID) { o[id.x] = t.SampleLevel(s, float3(0.51, 0.5, id.x), 0); }");
        auto out = buffer(nullptr, 96, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
        P<ID3D11UnorderedAccessView> uav;
        OK(device->CreateUnorderedAccessView(out, nullptr, &uav));
        ID3D11UnorderedAccessView* u = uav;
        ID3D11ShaderResourceView* v = view;
        for (int turn = 0; turn < 3; turn++) {
            frames(turn ? 60 : 0);
            for (int again = 0; again < 15; again++) {
                context->CSSetShader(cs, nullptr, 0);
                context->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
                context->CSSetShaderResources(0, 1, &v);
                context->Dispatch(1, 1, 1);
                frames(1);
            }
            auto got = contents<float>(out);
            for (UINT l = 0; l < layers; l++)
                if (std::abs(got[l * 4] - 0.5f) > 0.06f || std::abs(got[l * 4 + 1] - float(l) * 10 / 63) > 0.03f || std::abs(got[l * 4 + 3] - 200 / 255.f) > 0.02f)
                    FAIL("turn %d, layer %u of %u: %f %f %f", turn, l, layers, got[l * 4], got[l * 4 + 1], got[l * 4 + 3]);
        }
        auto p = look(t, 3);
        CHECK(p.at<uint64_t>(4, 2) == blocks[1][1][(2 * 32 + 2) * 2]);
    }
}

TEST(kept_targets) {
    // Drawn into once, left alone, and then used in each of the ways there are.
    for (int way = 0; way < 4; way++) {
        auto t = target(512, 512, DXGI_FORMAT_R8G8B8A8_UNORM, 1);
        clear(t, 0.2f, 0.4f, 0.6f, 1);
        std::vector<uint32_t> white(16 * 16, 0xFFFFFFFF);
        D3D11_BOX box = {32, 32, 0, 48, 48, 1};
        context->UpdateSubresource(t.texture, 0, &box, white.data(), 64, 0);
        frames(80);
        if (way == 1) {
            D3D11_BOX other = {300, 300, 0, 316, 316, 1};
            context->UpdateSubresource(t.texture, 0, &other, white.data(), 64, 0);
        } else if (way == 2) {
            drawInto(t);
            P<ID3D11DeviceContext1> one;
            OK(context->QueryInterface(IID_PPV_ARGS(&one)));
            float red[] = {1, 0, 0, 1};
            D3D11_RECT rect = {100, 100, 110, 110};
            one->ClearView(t.view, red, &rect, 1);
        } else if (way == 3) {
            clear(t, 0, 1, 0, 1);
        }
        auto p = look(t.texture, 0);
        if (way == 3) {
            PIXEL(p, 40, 40, 0, 255, 0, 255);
            continue;
        }
        PIXEL(p, 40, 40, 255, 255, 255, 255);
        PIXEL(p, 500, 20, 51, 102, 153, 255);
        if (way == 1) PIXEL(p, 310, 310, 255, 255, 255, 255);
        if (way == 2) PIXEL(p, 105, 105, 255, 0, 0, 255);
    }
}

TEST(kept_many) {
    // More than one submission can bring back, let go of in the middle of it all.
    std::vector<P<ID3D11Texture2D>> all;
    std::vector<P<ID3D11ShaderResourceView>> views;
    std::vector<uint32_t> texels[4];
    for (int i = 0; i < 24; i++) {
        all.push_back(texture(DXGI_FORMAT_R8G8B8A8_UNORM, i % 2 ? 4 : 1, texels));
        P<ID3D11ShaderResourceView> view;
        OK(device->CreateShaderResourceView(all.back(), nullptr, &view));
        views.push_back(view);
    }
    for (int turn = 0; turn < 6; turn++) {
        frames(15);
        for (size_t i = 0; i < views.size(); i += 2) sampled(views[i], 0, 6, "one of many");
        all.pop_back();
        views.pop_back();
    }
}

TEST(kept_end) {
    tiny = {};
    reader = {};
}
