// Layers of which nothing is to be seen: the picture stays as it is, and the chip has no work with them. What
// only looks like one of them is drawn.
#include "nine.h"

#include <array>

namespace {

const char* const SHADERS = R"(
cbuffer Numbers : register(b0) { float4 tint; };
Texture2D one : register(t0); SamplerState s : register(s0);
struct V { float4 at : SV_Position; float4 color : COLOR; float2 uv : TEXCOORD; };
V corner(float2 p : POSITION, float4 c : COLOR) { V v; v.at = float4(p, 0.5, 1); v.color = c; v.uv = p * 0.5 + 0.5; return v; }
float4 straight(V v) : SV_Target { return one.Sample(s, v.uv) * v.color * tint; }
float4 ahead(V v) : SV_Target { float4 c = one.Sample(s, v.uv) * v.color; clip(c.a - 0.001); c.rgb *= c.a; return c * tint; }
float4 bent(V v) : SV_Target { float4 c = one.Sample(s, v.uv) * v.color; c.a *= saturate(tint.a * 2); c.rgb = lerp(c.rgb, tint.rgb, 0.5); return c; }
float4 numbers(V v) : SV_Target { return tint; }
)";

struct Layer {
    const char* name;
    bool vain;
    const char* pixel = "straight";
    D3D11_BLEND from = D3D11_BLEND_SRC_ALPHA, to = D3D11_BLEND_INV_SRC_ALPHA;
    std::array<float, 4> tint = {1, 1, 1, 1}, opacity = {1, 1, 1, 1};   // the second of each corner
    DXGI_FORMAT colors = DXGI_FORMAT_R32G32B32A32_FLOAT;
    enum How { Plainly, Indexed, Cut, OnceEach, TwiceEach, Copied, Partly, Unbound, Wild, Unblended } how = Plainly;
};
const Layer LAYERS[] = {
    {.name = "a number of the game", .vain = true, .tint = {1, 1, 1, 0}},
    {.name = "colours of the corners", .vain = true, .opacity = {0, 0, 0, 0}},
    {.name = "the same in bytes", .vain = true, .opacity = {0, 0, 0, 0}, .colors = DXGI_FORMAT_R8G8B8A8_UNORM},
    {.name = "the same with blue first", .vain = true, .opacity = {0, 0, 0, 0}, .colors = DXGI_FORMAT_B8G8R8A8_UNORM},
    {.name = "times its opacity", .vain = true, .pixel = "ahead", .from = D3D11_BLEND_ONE, .opacity = {0, 0, 0, 0}},
    {.name = "between bounds", .vain = true, .pixel = "bent", .tint = {1, 0, 1, 0}},
    {.name = "added", .vain = true, .from = D3D11_BLEND_ONE, .to = D3D11_BLEND_ONE, .tint = {0, 0, 0, 0}},
    {.name = "added, with no numbers", .vain = true, .pixel = "numbers", .from = D3D11_BLEND_ONE, .to = D3D11_BLEND_ONE, .how = Layer::Unbound},
    {.name = "times white", .vain = true, .pixel = "numbers", .from = D3D11_BLEND_DEST_COLOR, .to = D3D11_BLEND_ZERO},
    {.name = "white times it", .vain = true, .pixel = "numbers", .from = D3D11_BLEND_ZERO, .to = D3D11_BLEND_SRC_COLOR},
    {.name = "by indices", .vain = true, .opacity = {0, 0, 0, 0}, .how = Layer::Indexed},
    {.name = "two strips", .vain = true, .opacity = {0, 0, 0, 0}, .how = Layer::Cut},
    {.name = "a colour for each", .vain = true, .how = Layer::OnceEach},

    {.name = "one corner to be seen", .vain = false, .opacity = {0, 0, 0, 1}},
    {.name = "one corner by indices", .vain = false, .opacity = {0, 0, 0, 1}, .how = Layer::Indexed},
    {.name = "one corner of a strip", .vain = false, .opacity = {0, 0, 0, 1}, .how = Layer::Cut},
    {.name = "the second of two", .vain = false, .how = Layer::TwiceEach},
    {.name = "numbers the chip has copied", .vain = false, .tint = {1, 1, 1, 0}, .how = Layer::Copied},
    {.name = "corners written over in part", .vain = false, .opacity = {0, 0, 0, 0}, .how = Layer::Partly},
    {.name = "nothing instead of what is there", .vain = false, .tint = {0, 0, 0, 0}, .how = Layer::Unblended},
    {.name = "nothing times what is there", .vain = false, .pixel = "numbers", .from = D3D11_BLEND_DEST_COLOR, .to = D3D11_BLEND_ZERO, .tint = {0, 0, 0, 0}},
    {.name = "less left of what is there", .vain = false, .to = D3D11_BLEND_BLEND_FACTOR, .tint = {1, 1, 1, 0}},
    {.name = "a texture of anything", .vain = false, .tint = {1, 1, 1, 0}, .how = Layer::Wild},
};

struct Corner {
    float at[2], color[4];
};
const float AT[4][2] = {{-1, 1}, {1, 1}, {-1, -1}, {1, -1}};

// All a layer is drawn with.
struct Ready {
    const Layer* layer;
    P<ID3D11PixelShader> pixel;
    P<ID3D11InputLayout> layout;
    P<ID3D11BlendState> blend;
    P<ID3D11Buffer> numbers, corners, each, indices;
    P<ID3D11ShaderResourceView> texture;
};

P<ID3D11ShaderResourceView> texel(DXGI_FORMAT format, const void* data) {
    D3D11_TEXTURE2D_DESC d = {1, 1, 1, 1, format, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_SUBRESOURCE_DATA from = {data, 16, 16};
    P<ID3D11Texture2D> texture;
    P<ID3D11ShaderResourceView> view;
    if (FAILED(device->CreateTexture2D(&d, &from, &texture)) || FAILED(device->CreateShaderResourceView(texture, nullptr, &view))) FAIL("no texture");
    return view;
}

class Layers {
public:
    Layers() {
        P<ID3DBlob> code;
        vertex_ = vertexShader(SHADERS, "corner", &code);
        const uint8_t white[4] = {255, 255, 255, 255};
        const float endless[4] = {INFINITY, INFINITY, INFINITY, INFINITY};
        auto plain = texel(DXGI_FORMAT_R8G8B8A8_UNORM, white), wild = texel(DXGI_FORMAT_R32G32B32A32_FLOAT, endless);
        std::vector<std::pair<std::string, P<ID3D11PixelShader>>> shaders;
        for (auto name : {"straight", "ahead", "bent", "numbers"}) shaders.push_back({name, pixelShader(SHADERS, name)});
        for (auto& l : LAYERS) {
            Ready r;
            r.layer = &l;
            for (auto& [name, shader] : shaders)
                if (name == l.pixel) r.pixel = shader;
            const bool each = l.how == Layer::OnceEach || l.how == Layer::TwiceEach;
            const D3D11_INPUT_ELEMENT_DESC layout[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"COLOR", 0, l.colors, each ? 1u : 0u, each ? 0u : 8u, each ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA, each ? 1u : 0u},
            };
            if (code && FAILED(device->CreateInputLayout(layout, 2, code->GetBufferPointer(), code->GetBufferSize(), &r.layout))) FAIL("no layout");
            D3D11_BLEND_DESC blend = {};
            blend.RenderTarget[0] = {l.how != Layer::Unblended, l.from, l.to, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15};
            if (l.how == Layer::Unblended) blend.RenderTarget[0].RenderTargetWriteMask = 7;
            if (FAILED(device->CreateBlendState(&blend, &r.blend))) FAIL("no blending");
            std::vector<Corner> corners;
            for (int k = 0; k < 4; k++) {
                Corner c = {{AT[k][0], AT[k][1]}, {1, 1, 1, l.opacity[size_t(k)]}};
                const uint8_t bytes[4] = {255, 255, 255, uint8_t(l.opacity[size_t(k)] * 255)};
                if (l.colors != DXGI_FORMAT_R32G32B32A32_FLOAT) memcpy(c.color, bytes, 4);
                corners.push_back(c);
            }
            r.corners = buffer(corners, D3D11_BIND_VERTEX_BUFFER);
            if (l.how == Layer::Partly) {
                const float full = 1;
                for (UINT k = 0; k < 4; k++) {
                    const UINT at = k * UINT(sizeof(Corner)) + 20;
                    const D3D11_BOX box = {at, 0, 0, at + 4, 1, 1};
                    context->UpdateSubresource(r.corners, 0, &box, &full, 0, 0);
                }
            }
            const std::vector<float> first = {1, 1, 1, l.how == Layer::OnceEach ? 1.f : 0.f, 1, 1, 1, l.how == Layer::OnceEach ? 0.f : 1.f};
            if (each) r.each = buffer(first, D3D11_BIND_VERTEX_BUFFER);
            if (l.how == Layer::Indexed) r.indices = buffer(std::vector<uint16_t>{9, 1, 2, 3, 4, 9}, D3D11_BIND_INDEX_BUFFER);
            if (l.how == Layer::Cut) r.indices = buffer(std::vector<uint16_t>{0, 1, 2, 0xFFFF, 1, 3, 2}, D3D11_BIND_INDEX_BUFFER);
            if (l.how != Layer::Unbound) r.numbers = buffer(l.tint.data(), 16, D3D11_BIND_CONSTANT_BUFFER);
            if (l.how == Layer::Copied) context->CopyResource(r.numbers, buffer(std::vector<float>{1, 1, 1, 1}, D3D11_BIND_CONSTANT_BUFFER));
            r.texture = l.how == Layer::Wild ? wild : plain;
            all.push_back(std::move(r));
        }
    }

    void put(const Ready& r) const {
        ID3D11Buffer *buffers[] = {r.corners, r.each}, *numbers = r.numbers;
        const UINT strides[] = {sizeof(Corner), 16}, offsets[] = {0, 0};
        ID3D11ShaderResourceView* seen = r.texture;
        const float none[4] = {};
        context->VSSetShader(vertex_, nullptr, 0);
        context->PSSetShader(r.pixel, nullptr, 0);
        context->IASetInputLayout(r.layout);
        context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->PSSetConstantBuffers(0, 1, &numbers);
        context->PSSetShaderResources(0, 1, &seen);
        context->OMSetBlendState(r.blend, none, ~0u);
        if (r.indices) context->IASetIndexBuffer(r.indices, DXGI_FORMAT_R16_UINT, 0);
        switch (r.layer->how) {
        case Layer::Indexed: return context->DrawIndexed(4, 1, -1);
        case Layer::Cut: return context->DrawIndexed(7, 0, 0);
        case Layer::OnceEach: return context->DrawInstanced(4, 1, 0, 1);
        case Layer::TwiceEach: return context->DrawInstanced(4, 2, 0, 0);
        default: return context->Draw(4, 0);
        }
    }

    std::vector<Ready> all;

private:
    P<ID3D11VertexShader> vertex_;
};

// How far a pixel is from what it was cleared to.
int changed(const Picture& p, UINT x, UINT y) {
    const uint32_t v = p.at<uint32_t>(x, y);
    const int was[4] = {51, 102, 153, 204};
    int most = 0;
    for (int k = 0; k < 4; k++) most = std::max(most, std::abs(int(v >> 8 * k & 255) - was[k]));
    return most;
}
void begin(const Target& t, ID3D11DepthStencilView* depth = nullptr) {
    clear(t, 0.2f, 0.4f, 0.6f, 0.8f);
    drawInto(t, depth);
}

std::string figures() {
    std::string text;
    const char* folder = getenv("GAMEDECK_PACE");
    FILE* file = folder ? fopen((std::string(folder) + "\\" + std::to_string(GetCurrentProcessId())).c_str(), "rb") : nullptr;
    if (!file) return text;
    char part[1024];
    while (size_t read = fread(part, 1, sizeof part, file)) text.append(part, read);
    fclose(file);
    return text;
}
double figure(const std::string& text, const char* name) {
    const size_t at = text.find(" " + std::string(name) + " ");
    return at == std::string::npos ? -1 : atof(text.c_str() + at + strlen(name) + 2);
}

// A window to show pictures in, for the figures of them.
struct Screen {
    HWND window = nullptr;
    P<IDXGISwapChain> chain;
    Target t;
    std::string text;

    bool begin() {
        WNDCLASSA c = {};
        c.lpfnWndProc = DefWindowProcA;
        c.hInstance = GetModuleHandleA(nullptr);
        c.lpszClassName = "vain";
        RegisterClassA(&c);
        window = CreateWindowA("vain", "vain", WS_POPUP | WS_VISIBLE, 0, 0, 320, 200, nullptr, nullptr, c.hInstance, nullptr);
        DXGI_SWAP_CHAIN_DESC d = {};
        d.BufferDesc.Width = 320;
        d.BufferDesc.Height = 200;
        d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 1;
        d.OutputWindow = window;
        d.Windowed = TRUE;
        P<IDXGIDevice> dxgi;
        P<IDXGIAdapter> adapter;
        P<IDXGIFactory> factory;
        return SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
               SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory))) && SUCCEEDED(factory->CreateSwapChain(device, &d, &chain)) &&
               SUCCEEDED(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t.texture))) &&
               SUCCEEDED(device->CreateRenderTargetView(t.texture, nullptr, &t.view));
    }
    ~Screen() {
        context->ClearState();
        t = {};
        chain = {};
        DestroyWindow(window);
    }
    // Shows what [draw] draws until the figures were written down so many times again. How often what is
    // called [name] was counted in each frame then.
    double counted(const char* name, int rounds, const std::function<void()>& draw) {
        for (int i = 0; i < rounds; i++) {
            const std::string before = figures();
            for (ULONGLONG until = GetTickCount64() + 5000; GetTickCount64() < until && (text = figures()) == before;) {
                ::begin(t);
                draw();
                CHECK(SUCCEEDED(chain->Present(0, 0)));
            }
        }
        return figure(text, name) / figure(text, "frames");
    }
};

// One shader for several looks, as games write them, and what comes of it with some numbers.
const char* const LOOKS = R"(
cbuffer Numbers : register(b0) { float4 tint; float glow, other, unused, more; uint4 ways; };
Texture2D one : register(t0); Texture2D two : register(t1); SamplerState s : register(s0);
float4 many(float4 at : SV_Position, float4 color : COLOR, float2 uv : TEXCOORD) : SV_Target {
    float4 c = one.Sample(s, uv);
    [branch] if (other > 0.5) c = two.Sample(s, uv);
    c.rgb += glow * two.Sample(s, uv).rgb;
    c.rgb = lerp(c.rgb, tint.rgb, tint.a);
    if (ways.x == 2) c.rg = c.gr;
    return c * color;
}
)";
struct Numbers {
    float tint[4], glow, other, unused, more;
    uint32_t ways[4];
};
const int ONE[4] = {100, 50, 20, 255};
int two[4] = {30, 60, 90, 255};

Numbers numbersOf(int n) {
    const float steps[4] = {0, 1, 0.5f, 0};
    Numbers out = {{0.2f, 0.4f, 0.8f, steps[n >> 2 & 3]}, steps[n & 3], float(n >> 4 & 1), 0.3f, float(n), {uint32_t(n >> 5 & 1) * 2, 7, 8, 9}};
    return out;
}
std::array<int, 4> lookOf(const Numbers& n) {
    float c[4];
    for (int k = 0; k < 3; k++) {
        c[k] = float(n.other > 0.5f ? two[k] : ONE[k]) + n.glow * float(two[k]);
        c[k] += (n.tint[k] * 255 - c[k]) * n.tint[3];
    }
    if (n.ways[0] == 2) std::swap(c[0], c[1]);
    return {int(std::lround(c[0])), int(std::lround(c[1])), int(std::lround(c[2])), 255};
}

class Looks {
public:
    Looks() {
        P<ID3DBlob> code;
        vertex_ = vertexShader(SHADERS, "corner", &code);
        pixel_ = pixelShader(LOOKS, "many");
        const D3D11_INPUT_ELEMENT_DESC layout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (code && FAILED(device->CreateInputLayout(layout, 2, code->GetBufferPointer(), code->GetBufferSize(), &layout_))) FAIL("no layout");
        std::vector<Corner> corners;
        for (auto& at : AT) corners.push_back({{at[0], at[1]}, {1, 1, 1, 1}});
        corners_ = buffer(corners, D3D11_BIND_VERTEX_BUFFER);
        changing = buffer(nullptr, sizeof(Numbers), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC);
        const uint8_t first[4] = {uint8_t(ONE[0]), uint8_t(ONE[1]), uint8_t(ONE[2]), 255};
        textures_[0] = texel(DXGI_FORMAT_R8G8B8A8_UNORM, first);
        const D3D11_TEXTURE2D_DESC d = {2, 2, 2, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        if (FAILED(device->CreateTexture2D(&d, nullptr, &second_)) || FAILED(device->CreateShaderResourceView(second_, nullptr, &textures_[1]))) FAIL("no texture");
        paint(30, 60, 90, 2);
    }
    // Gives the second texture another colour, or only its first mip.
    void paint(int r, int g, int b, UINT mips) {
        two[0] = r, two[1] = g, two[2] = b;
        const uint8_t t[4] = {uint8_t(r), uint8_t(g), uint8_t(b), 255};
        uint8_t all[4][4];
        for (auto& to : all) memcpy(to, t, 4);
        for (UINT mip = 0; mip < mips; mip++) context->UpdateSubresource(second_, mip, nullptr, all, 8, 16);
    }
    void set(ID3D11Buffer* numbers) const {
        ID3D11Buffer* corners = corners_;
        ID3D11ShaderResourceView* seen[] = {textures_[0], textures_[1]};
        const UINT stride = sizeof(Corner), offset = 0;
        context->VSSetShader(vertex_, nullptr, 0);
        context->PSSetShader(pixel_, nullptr, 0);
        context->IASetInputLayout(layout_);
        context->IASetVertexBuffers(0, 1, &corners, &stride, &offset);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->PSSetConstantBuffers(0, 1, &numbers);
        context->PSSetShaderResources(0, 2, seen);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
    }
    // All of them, each in a square of its own.
    void all() const {
        set(changing);
        for (int n = 0; n < 64; n++) {
            const D3D11_VIEWPORT v = {float(n % 8 * 8), float(n / 8 * 8), 8, 8, 0, 1};
            context->RSSetViewports(1, &v);
            const Numbers numbers = numbersOf(n);
            D3D11_MAPPED_SUBRESOURCE m;
            if (FAILED(context->Map(changing, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return FAIL("cannot be written");
            memcpy(m.pData, &numbers, sizeof numbers);
            context->Unmap(changing, 0);
            context->Draw(4, 0);
        }
    }

    P<ID3D11Buffer> changing;

private:
    P<ID3D11VertexShader> vertex_;
    P<ID3D11PixelShader> pixel_;
    P<ID3D11InputLayout> layout_;
    P<ID3D11Buffer> corners_;
    P<ID3D11Texture2D> second_;
    P<ID3D11ShaderResourceView> textures_[2];
};

}  // namespace

// Drawn or not, each leaves the picture as it should be, before and after it is known which are in vain.
TEST(layers_and_what_is_seen) {
    Layers layers;
    auto t = target();
    for (int round = 0; round < 3; round++) {
        for (auto& r : layers.all) {
            begin(t);
            layers.put(r);
            // What endless light comes to is each chip's own business.
            if (r.layer->how == Layer::Wild) continue;
            const int far = changed(look(t.texture), 60, 60);
            if (r.layer->vain ? far > 1 : far < 20) FAIL("%s, time %d: off by %d", r.layer->name, round, far);
        }
        Sleep(200);
    }
}

// One that nobody sees, but that leaves its depth behind, or a mark, or is counted.
TEST(layers_that_do_more) {
    Layers layers;
    const Ready &hidden = layers.all[0], *white = nullptr;
    for (auto& r : layers.all)
        if (!strcmp(r.layer->name, "white times it")) white = &r;
    auto t = target();
    P<ID3D11Texture2D> texture;
    P<ID3D11DepthStencilView> depth;
    D3D11_TEXTURE2D_DESC d = {64, 64, 1, 1, DXGI_FORMAT_D24_UNORM_S8_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    OK(device->CreateTexture2D(&d, nullptr, &texture));
    OK(device->CreateDepthStencilView(texture, nullptr, &depth));
    P<ID3D11DepthStencilState> writes, marks, marked;
    D3D11_DEPTH_STENCIL_DESC s = {};
    s.DepthEnable = TRUE;
    s.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    s.DepthFunc = D3D11_COMPARISON_LESS;
    OK(device->CreateDepthStencilState(&s, &writes));
    s = {};
    s.StencilEnable = TRUE;
    s.StencilReadMask = s.StencilWriteMask = 255;
    s.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
    s.BackFace = s.FrontFace;
    OK(device->CreateDepthStencilState(&s, &marks));
    s.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_COMPARISON_EQUAL};
    s.BackFace = s.FrontFace;
    OK(device->CreateDepthStencilState(&s, &marked));
    P<ID3D11Query> counts;
    const D3D11_QUERY_DESC q = {D3D11_QUERY_OCCLUSION, 0};
    OK(device->CreateQuery(&q, &counts));
    auto cover = [&] {
        layers.put(*white);
        context->OMSetBlendState(nullptr, nullptr, ~0u);
        context->Draw(4, 0);
    };
    for (int round = 0; round < 3; round++) {
        // What comes at the same depth does not come through.
        begin(t, depth);
        context->ClearDepthStencilView(depth, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1, 0);
        context->OMSetDepthStencilState(writes, 0);
        layers.put(hidden);
        cover();
        CHECK(changed(look(t.texture), 60, 60) <= 1);
        // What asks for the mark does.
        begin(t, depth);
        context->OMSetDepthStencilState(marks, 1);
        layers.put(hidden);
        context->OMSetDepthStencilState(marked, 1);
        cover();
        CHECK(changed(look(t.texture), 60, 60) >= 20);
        begin(t);
        context->OMSetDepthStencilState(nullptr, 0);
        context->Begin(counts);
        layers.put(hidden);
        context->End(counts);
        UINT64 pixels = 0;
        HRESULT hr = S_FALSE;
        for (int i = 0; i < 5000 && hr == S_FALSE; i++, Sleep(1)) hr = context->GetData(counts, &pixels, sizeof pixels, 0);
        CHECK(hr == S_OK && pixels == 64 * 64);
        Sleep(200);
    }
}

TEST(nine_and_what_is_seen) {
    IDirect3DDevice9* d = nine(false);
    if (!d) return;
    OK(d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE));
    OK(d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA));
    OK(d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA));
    for (int round = 0; round < 3; round++) {
        OK(d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF336699, 1, 0));
        rectangle(d, 0, 0, 64, 64, 0x00FFFFFF);
        rectangle(d, 32, 0, 64, 64, 0xFFFF0000);
        auto s = seen(d);
        CHECK((s.at(8, 8) & 0xFFFFFF) == 0x336699);
        CHECK((s.at(48, 8) & 0xFFFFFF) == 0xFF0000);
        Sleep(100);
    }
}

// The figures say how many of a frame's draws were left out: all those that are in vain, and no others.
TEST(shown_in_vain) {
    if (!getenv("GAMEDECK_PACE")) return void(printf("info: nobody reads the figures here\n"));
    Layers layers;
    Screen screen;
    if (!screen.begin()) return FAIL("no screen");
    std::vector<const Ready*> all;
    int wanted = 0;
    for (auto& r : layers.all) {
        all.push_back(&r);
        wanted += r.layer->vain;
    }
    const double are = screen.counted("vain", 3, [&] {
        for (auto r : all) layers.put(*r);
    });
    printf("info: of %zu layers in a frame %.2f were left out, and %d change nothing\ninfo: %s\n", all.size(), are, wanted, screen.text.c_str());
    if (std::fabs(are - wanted) < 0.5) return;
    FAIL("%.2f were left out, not %d", are, wanted);
    for (auto r : all) {
        const double is = screen.counted("vain", 2, [&] { layers.put(*r); });
        if (std::fabs(is - r->layer->vain) > 0.2) FAIL("%s: %.2f of each were left out", r->layer->name, is);
    }
}

// A shader for several looks gives each of them, before and after there is a shorter one for some.
TEST(looks_of_one_shader) {
    Looks looks;
    auto t = target();
    for (int round = 0; round < 90; round++) {
        // It was of a single colour, then of two, then of one again.
        if (round == 50) looks.paint(90, 0, 45, 1);
        if (round == 70) looks.paint(0, 81, 9, 2);
        begin(t);
        looks.all();
        if (round % 5) continue;
        auto p = look(t.texture);
        for (int n = 0; n < 64; n++) {
            const auto want = lookOf(numbersOf(n));
            PIXEL(p, UINT(n % 8 * 8 + 4), UINT(n / 8 * 8 + 4), want[0], want[1], want[2], want[3], 3);
        }
        Sleep(20);
    }
    // Numbers that the chip copies are not known here, and what was known of the old ones is not true any more.
    const Numbers plain = numbersOf(0), other = numbersOf(0b110101);
    auto fixed = buffer(&plain, sizeof plain, D3D11_BIND_CONSTANT_BUFFER), from = buffer(&other, sizeof other, D3D11_BIND_CONSTANT_BUFFER);
    for (int copied = 0; copied < 2; copied++) {
        if (copied) context->CopyResource(fixed, from);
        else {
            begin(t);
            looks.set(fixed);
        }
        context->Draw(4, 0);
        const auto want = lookOf(copied ? other : plain);
        PIXEL(look(t.texture), 30, 30, want[0], want[1], want[2], want[3], 3);
    }
}

TEST(shown_shorter) {
    if (!getenv("GAMEDECK_PACE")) return void(printf("info: nobody reads the figures here\n"));
    Looks looks;
    Screen screen;
    if (!screen.begin()) return FAIL("no screen");
    const double shorter = screen.counted("shorter", 4, [&] { looks.all(); });
    printf("info: of 64 draws in a frame %.2f had a shorter shader\ninfo: %s\n", shorter, screen.text.c_str());
    CHECK(shorter >= 4);
}
