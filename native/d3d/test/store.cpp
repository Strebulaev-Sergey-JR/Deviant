// Textures that leave the memory while nobody looks, and come back. The times are shortened from
// outside; without a place to keep them these tests only show that nothing changes.
#include "check.h"

#include "../src/blocks.h"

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
    int light = 200, dark = 40;
    P<ID3D11Texture2D> texture;
    P<ID3D11ShaderResourceView> view;
    P<ID3D11VertexShader> vs;
    P<ID3D11PixelShader> ps;

    void make(UINT mips = 5) {
        std::vector<uint32_t> texels[5];
        D3D11_SUBRESOURCE_DATA from[5] = {};
        for (UINT mip = 0; mip < 5; mip++) {
            UINT side = SIDE >> mip;
            for (UINT i = 0; i < side * side; i++) texels[mip].push_back(0xFF000000 | 0x010101 * (mip ? 120 : shade(i)));
            from[mip] = {texels[mip].data(), side * 4, 0};
        }
        D3D11_TEXTURE2D_DESC d = {SIDE, SIDE, 5, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        d.MipLevels = mips;
        OK(device->CreateTexture2D(&d, from, &texture));
        OK(device->CreateShaderResourceView(texture, nullptr, &view));
        vs = vertexShader("float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0, 1); }");
        ps = pixelShader("Texture2D t : register(t0); SamplerState s : register(s0);"
                         "float4 ps(float4 p : SV_Position) : SV_Target { return t.SampleLevel(s, p.xy / 64, 0); }");
    }
    int shade(UINT i) const { return (i % SIDE / 8 + i / SIDE / 8) % 2 ? light : dark; }
    // As a game does that puts another picture where the last one was.
    void rewrite() {
        std::swap(light, dark);
        std::vector<uint32_t> texels;
        for (UINT i = 0; i < SIDE * SIDE; i++) texels.push_back(0xFF000000 | 0x010101 * shade(i));
        context->UpdateSubresource(texture, 0, nullptr, texels.data(), SIDE * 4, 0);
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
            for (UINT x = 0; x < 64; x++) worst = std::max(worst, std::abs(int(p.at<uint32_t>(x, y) & 255) - ((x + y) % 2 ? light : dark)));
        if (worst > 10) FAIL("%s: off by %d", when, worst);
    }
};

// The files of the store, whose names begin with 32 digits.
std::vector<std::string> kept() {
    std::vector<std::string> all;
    char folder[MAX_PATH];
    const DWORD length = GetEnvironmentVariableA("GAMEDECK_TEXTURE_STORE", folder, sizeof folder);
    if (!length || length >= sizeof folder) return all;
    WIN32_FIND_DATAA found;
    const HANDLE search = FindFirstFileA((std::string(folder) + "\\*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return all;
    do
        if (strlen(found.cFileName) >= 32) all.push_back(std::string(folder) + "\\" + found.cFileName);
    while (FindNextFileA(search, &found));
    FindClose(search);
    return all;
}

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

TEST(kept_taken_apart) {
    // Blocks of any kind there is, against what the chip makes of them.
    constexpr UINT WIDE = 64, HIGH = 128;
    uint32_t state = 77;
    auto chance = [&] {
        state ^= state << 13;
        state ^= state >> 17;
        return state ^= state << 5;
    };
    const struct {
        DXGI_FORMAT format;
        gd::Blocks kind;
        int near;
    } kinds[] = {{DXGI_FORMAT_BC2_UNORM, gd::Blocks::Bc2, 3}, {DXGI_FORMAT_BC3_UNORM, gd::Blocks::Bc3, 3}, {DXGI_FORMAT_BC7_UNORM, gd::Blocks::Bc7, 0}};
    auto cs = computeShader("Texture2D<float4> t : register(t0); RWStructuredBuffer<uint> o : register(u0);"
                            "[numthreads(8, 8, 1)] void cs(uint3 id : SV_DispatchThreadID) {"
                            " uint4 c = uint4(t.Load(int3(id.xy, 0)) * 255 + 0.5); o[id.y * 64 + id.x] = c.r | c.g << 8 | c.b << 16 | c.a << 24; }");
    for (auto& k : kinds) {
        std::vector<uint32_t> blocks(WIDE / 4 * HIGH / 4 * 4);
        for (auto& b : blocks) b = chance() ^ chance() << 7;
        // The kind of a block is told by its lowest bit that is set.
        if (k.kind == gd::Blocks::Bc7)
            for (UINT i = 0; i < blocks.size(); i += 4) blocks[i] = (blocks[i] & ~255u) | ((blocks[i] | 1u) << (i / 4 % 8) & 255u);
        std::vector<uint8_t> own(WIDE * HIGH * 4);
        for (UINT y = 0; y < HIGH; y += 4) gd::plainOf(k.kind, reinterpret_cast<const uint8_t*>(&blocks[y / 4 * WIDE / 4 * 4]), WIDE, 4, &own[y * WIDE * 4], WIDE * 4);
        D3D11_TEXTURE2D_DESC d = {WIDE, HIGH, 1, 1, k.format, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA from = {blocks.data(), WIDE * 4, 0};
        P<ID3D11Texture2D> t;
        OK(device->CreateTexture2D(&d, &from, &t));
        P<ID3D11ShaderResourceView> view;
        OK(device->CreateShaderResourceView(t, nullptr, &view));
        auto out = buffer(nullptr, WIDE * HIGH * 4, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4);
        P<ID3D11UnorderedAccessView> uav;
        OK(device->CreateUnorderedAccessView(out, nullptr, &uav));
        ID3D11UnorderedAccessView* u = uav;
        ID3D11ShaderResourceView* v = view;
        context->ClearState();
        context->CSSetShader(cs, nullptr, 0);
        context->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
        context->CSSetShaderResources(0, 1, &v);
        context->Dispatch(WIDE / 8, HIGH / 8, 1);
        context->ClearState();
        auto got = contents<uint8_t>(out);
        int worst = 0;
        size_t at = 0;
        for (size_t i = 0; i < own.size(); i++)
            if (int off = std::abs(int(got[i]) - int(own[i])); off > worst) worst = off, at = i;
        if (worst > k.near) FAIL("format %d: off by %d at %u,%u", k.format, worst, UINT(at / 4 % WIDE), UINT(at / 4 / WIDE));
    }
}

TEST(kept_halved) {
    // Stripes two texels wide. Drawn at a quarter of its size, the chip looks between the two dark ones every
    // time, though half of the picture is bright. With a mip of half the size it sees what is there.
    constexpr UINT LARGE = 1024;
    std::vector<uint32_t> stripes(LARGE * LARGE);
    for (UINT i = 0; i < LARGE * LARGE; i++) stripes[i] = 0xFF000000 | 0x010101 * ((i + 1) / 2 % 2 ? 40 : 200);
    D3D11_TEXTURE2D_DESC d = {LARGE, LARGE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    P<ID3D11Texture2D> t, layered;
    OK(device->CreateTexture2D(&d, nullptr, &t));
    context->UpdateSubresource(t, 0, nullptr, stripes.data(), LARGE * 4, 0);
    // Another with mips of its own, each of its own brightness.
    d.Width = d.Height = 64;
    d.MipLevels = 4;
    std::vector<uint32_t> even[4];
    D3D11_SUBRESOURCE_DATA from[4] = {};
    for (UINT mip = 0; mip < 4; mip++) {
        even[mip].assign(64 * 64, 0xFF000000 | 0x010101 * (mip * 60));
        from[mip] = {even[mip].data(), 256, 0};
    }
    OK(device->CreateTexture2D(&d, from, &layered));
    P<ID3D11ShaderResourceView> view, other;
    OK(device->CreateShaderResourceView(t, nullptr, &view));
    OK(device->CreateShaderResourceView(layered, nullptr, &other));
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    P<ID3D11SamplerState> sampler;
    OK(device->CreateSamplerState(&sd, &sampler));
    auto vs = vertexShader("float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0, 1); }");
    const std::string head = "Texture2D a : register(t0); Texture2D b : register(t1); SamplerState s : register(s0); float4 ps(float4 p : SV_Position) : SV_Target { return ";
    auto small = pixelShader((head + "a.Sample(s, p.xy / 256); }").c_str()), full = pixelShader((head + "a.Sample(s, p.xy / 1024); }").c_str());
    auto level = pixelShader((head + "a.SampleLevel(s, p.xy / 256, 0); }").c_str());
    auto both = pixelShader((head + "float4(a.Sample(s, p.xy / 256).r, b.Sample(s, p.xy / 16).r, 0, 1); }").c_str());
    auto into = target(256, 256, DXGI_FORMAT_R8G8B8A8_UNORM, 1);
    auto draw = [&](ID3D11PixelShader* ps) {
        context->ClearState();
        clear(into, 0, 0, 0, 0);
        drawInto(into);
        ID3D11ShaderResourceView* views[] = {view, other};
        ID3D11SamplerState* s = sampler;
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs, nullptr, 0);
        context->PSSetShader(ps, nullptr, 0);
        context->PSSetShaderResources(0, 2, views);
        context->PSSetSamplers(0, 1, &s);
        context->Draw(3, 0);
        return look(into.texture);
    };
    auto shown = [&](const char* when, int wanted, int instead) {
        auto p = draw(small);
        if (std::abs(int(p.at<uint32_t>(100, 100) & 255) - instead) > 6) PIXEL(p, 100, 100, wanted, wanted, wanted, 255, 6);
        p = draw(full);
        for (UINT x = 101; x < 105; x++) {
            const int is = (x + 1) / 2 % 2 ? 40 : 200;
            if (std::abs(int(p.at<uint32_t>(x, 100) & 255) - is) > 8) FAIL("%s: %u, not %d", when, p.at<uint32_t>(x, 100) & 255, is);
        }
        // Where the shader names the mip, and where the sampler is there for others too, all is as it was.
        PIXEL(draw(level), 100, 100, 40, 40, 40, 255, 6);
        PIXEL(draw(both), 100, 100, 40, 120, 0, 255, 6);
    };
    const char* smaller = getenv("GAMEDECK_TEXTURE_SMALL");
    const int later = smaller && *smaller == '1' ? 120 : 40;
    shown("at first", 40, later);  // if it is known from an earlier run it may be there already
    for (int i = 0; i < 100; i++) {
        draw(small);
        frames(1);
    }
    shown("later", later, later);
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

TEST(kept_reloaded) {
    // As after the death of a character: what was put away is needed all at once, far more than one
    // submission brings back, and some of it is written anew before it is back.
    constexpr int COUNT = 8;
    Squares all[COUNT];
    Target seen[COUNT];
    for (int i = 0; i < COUNT; i++) {
        all[i].light -= i * 3;
        all[i].dark += i * 3;
        all[i].make();
        if (!all[i].view) return;
        seen[i] = target(64, 64);
    }
    for (int round = 0; round < 2; round++) {
        // Drawn into all the time, for what is missing not to be waited for, but nobody looks at the textures.
        for (int n = 0; n < 60; n++) {
            for (int i = 0; i < COUNT; i++) all[i].draw(seen[i], false);
            frames(1);
        }
        for (int n = 0; n < 30; n++) {
            for (int i = 0; i < COUNT; i++) {
                if (i % 4 == round && n == i / 4) all[i].rewrite();
                all[i].draw(seen[i], true);
            }
            frames(1);
        }
        for (int i = 0; i < COUNT; i++) {
            char when[64];
            snprintf(when, sizeof when, "texture %d in round %d", i, round);
            all[i].check(seen[i], when);
        }
    }
}

TEST(kept_long) {
    // A long game: again and again textures are put away and needed at once, and now and then something goes
    // wrong just then. The files cannot be opened, there is no memory, or no room on the disk for what is new.
    // Whatever it was, once it is over each of them is whole again.
    constexpr int COUNT = 8;
    Squares all[COUNT];
    Target seen[COUNT];
    for (int i = 0; i < COUNT; i++) {
        all[i].light -= i * 3 + 1;
        all[i].dark += i * 3 + 1;
        all[i].make(i % 2 ? 1 : 5);
        if (!all[i].view) return;
        seen[i] = target(64, 64);
    }
    const auto draw = [&](bool look, ULONGLONG time) {
        for (const ULONGLONG from = GetTickCount64(); GetTickCount64() - from < time;) {
            for (int i = 0; i < COUNT; i++) all[i].draw(seen[i], look);
            frames(1);
        }
    };
    static const char* const troubles[] = {"nothing", "files that cannot be opened", "no memory", "a full disk"};
    for (int round = 0; round < 12; round++) {
        draw(false, 700);
        const int trouble = round % 4;
        std::vector<HANDLE> held;
        if (trouble == 1)
            for (auto& path : kept()) held.push_back(CreateFileA(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        else if (trouble) SetEnvironmentVariableA("GAMEDECK_TEST_SHORT", trouble == 2 ? "1" : "2");
        draw(true, 200);
        // What the game writes has to go somewhere.
        if (trouble != 2) all[round % COUNT].rewrite();
        draw(true, 100);
        for (HANDLE h : held)
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        SetEnvironmentVariableA("GAMEDECK_TEST_SHORT", nullptr);
        draw(true, 700);
        for (int i = 0; i < COUNT; i++) {
            char when[96];
            snprintf(when, sizeof when, "texture %d in round %d, after %s", i, round, troubles[trouble]);
            all[i].check(seen[i], when);
        }
    }
}

TEST(kept_lost) {
    // Somebody has deleted what lay on the disk: what is left of a texture is drawn, not a black one, and what the
    // game writes from then on is there as ever.
    const auto nameOf = [](const std::string& path) { return path.substr(path.find_last_of('\\') + 1, 32); };
    std::vector<std::string> before;
    for (auto& path : kept()) before.push_back(nameOf(path));
    Squares squares[3];
    Target seen = target(64, 64);
    for (auto& s : squares) {
        s.light -= int(&s - squares) * 5 + 2;
        s.make();
        if (!s.view) return;
    }
    frames(80);
    for (auto& path : kept())
        if (std::find(before.begin(), before.end(), nameOf(path)) == before.end()) DeleteFileA(path.c_str());
    for (auto& s : squares) {
        for (int n = 0; n < 10; n++) {
            s.draw(seen, true);
            frames(1);
        }
        context->ClearState();
        const auto p = look(seen.texture);
        const int middle = int(p.at<uint32_t>(32, 32) & 255);
        if (middle < 30 || middle > 210) FAIL("a lost texture is drawn as %d", middle);
        s.rewrite();
        s.draw(seen, true);
        s.check(seen, "written anew after it was lost");
    }
}

TEST(kept_end) {
    tiny = {};
    reader = {};
}
