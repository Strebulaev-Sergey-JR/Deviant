// Drawing: vertices, textures, blending, depth, and every stage of the pipeline.
#include "check.h"

static const char* BASIC = R"(
cbuffer C : register(b0) { float4 color; float4 shift; };
struct V { float4 p : SV_Position; float4 c : COLOR; float2 t : TEXCOORD; };
V vs(float3 p : POSITION, float4 c : COLOR, float2 t : TEXCOORD) { V v; v.p = float4(p, 1) + shift; v.c = c; v.t = t; return v; }
V full(uint id : SV_VertexID) { V v; v.t = float2(id << 1 & 2, id & 2); v.p = float4(v.t * float2(2, -2) + float2(-1, 1), 0.5, 1); v.c = 1; return v; }
float4 ps(V v) : SV_Target { return v.c; }
float4 constant(V v) : SV_Target { return color; }
Texture2D tex : register(t0);
SamplerState sam : register(s0);
float4 sampled(V v) : SV_Target { return tex.Sample(sam, v.t); }
float4 loaded(V v) : SV_Target { return tex.Load(int3(v.p.xy, 0)); }
)";

struct Vertex {
    float p[3], c[4], t[2];
};
static const D3D11_INPUT_ELEMENT_DESC LAYOUT[] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"color", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_VERTEX_DATA, 0},
};

static void setBasic() {
    P<ID3DBlob> code;
    auto vs = vertexShader(BASIC, "vs", &code);
    auto ps = pixelShader(BASIC);
    P<ID3D11InputLayout> layout;
    if (code && FAILED(device->CreateInputLayout(LAYOUT, 3, code->GetBufferPointer(), code->GetBufferSize(), &layout))) FAIL("no layout");
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetInputLayout(layout);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}
static void setFull(const char* pixel) {
    auto vs = vertexShader(BASIC, "full");
    auto ps = pixelShader(BASIC, pixel);
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}
static void setVertices(ID3D11Buffer* b, UINT stride = sizeof(Vertex), UINT offset = 0, UINT slot = 0) { context->IASetVertexBuffers(slot, 1, &b, &stride, &offset); }
static void setConstants(ID3D11Buffer* b) {
    context->VSSetConstantBuffers(0, 1, &b);
    context->PSSetConstantBuffers(0, 1, &b);
}
static std::vector<Vertex> quad(float l, float t, float r, float b, float z, float red, float green, float blue, float alpha) {
    Vertex a = {{l, t, z}, {red, green, blue, alpha}, {0, 0}}, c = {{r, t, z}, {red, green, blue, alpha}, {1, 0}}, d = {{l, b, z}, {red, green, blue, alpha}, {0, 1}},
           e = {{r, b, z}, {red, green, blue, alpha}, {1, 1}};
    return {a, c, d, d, c, e};
}

TEST(clears) {
    auto t = target();
    clear(t, 1, 0.5f, 0.25f, 0);
    auto p = look(t.texture);
    PIXEL(p, 0, 0, 255, 128, 64, 0);
    PIXEL(p, 63, 63, 255, 128, 64, 0);
    // The later of two holds.
    clear(t, 1, 0, 0, 1);
    clear(t, 0, 1, 0, 1);
    PIXEL(look(t.texture), 5, 5, 0, 255, 0, 255);
}

TEST(triangles) {
    auto t = target();
    clear(t, 0, 0, 1, 1);
    drawInto(t);
    setBasic();
    // The left half, counted from the top.
    auto v = buffer(quad(-1, 1, 0, -1, 0.5f, 1, 0, 0, 1), D3D11_BIND_VERTEX_BUFFER);
    auto c = buffer(std::vector<float>{0, 0, 0, 0, 0, 0, 0, 0}, D3D11_BIND_CONSTANT_BUFFER);
    setVertices(v);
    setConstants(c);
    context->Draw(6, 0);
    auto p = look(t.texture);
    PIXEL(p, 10, 10, 255, 0, 0, 255);
    PIXEL(p, 31, 63, 255, 0, 0, 255);
    PIXEL(p, 32, 0, 0, 0, 255, 255);
    // Only the first triangle, in the upper left corner.
    clear(t, 0, 0, 0, 1);
    context->Draw(3, 0);
    p = look(t.texture);
    PIXEL(p, 2, 2, 255, 0, 0, 255);
    PIXEL(p, 29, 60, 0, 0, 0, 255);
    // Turned away from the eye it is not drawn.
    clear(t, 0, 0, 0, 1);
    auto back = quad(-1, 1, 1, -1, 0.5f, 1, 1, 1, 1);
    std::swap(back[1], back[2]);
    std::swap(back[4], back[5]);
    auto b = buffer(back, D3D11_BIND_VERTEX_BUFFER);
    setVertices(b);
    context->Draw(6, 0);
    PIXEL(look(t.texture), 30, 30, 0, 0, 0, 255);
}

TEST(constants_change_between_draws) {
    auto t = target();
    clear(t, 0, 0, 0, 1);
    drawInto(t);
    setBasic();
    auto vs = vertexShader(BASIC);
    auto ps = pixelShader(BASIC, "constant");
    context->PSSetShader(ps, nullptr, 0);
    auto v = buffer(quad(-1, 1, -0.5f, -1, 0.5f, 1, 1, 1, 1), D3D11_BIND_VERTEX_BUFFER);
    setVertices(v);
    auto dynamic = buffer(nullptr, 32, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC);
    auto usual = buffer(nullptr, 32, D3D11_BIND_CONSTANT_BUFFER);
    float colors[4][8] = {{1, 0, 0, 1, 0, 0, 0, 0}, {0, 1, 0, 1, 0.5f, 0, 0, 0}, {0, 0, 1, 1, 1, 0, 0, 0}, {1, 1, 0, 1, 1.5f, 0, 0, 0}};
    for (int i = 0; i < 4; i++) {
        if (i % 2) {
            context->UpdateSubresource(usual, 0, nullptr, colors[i], 0, 0);
            setConstants(usual);
        } else {
            D3D11_MAPPED_SUBRESOURCE m;
            OK(context->Map(dynamic, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            memcpy(m.pData, colors[i], 32);
            context->Unmap(dynamic, 0);
            setConstants(dynamic);
        }
        context->Draw(6, 0);
    }
    auto p = look(t.texture);
    PIXEL(p, 8, 30, 255, 0, 0, 255);
    PIXEL(p, 24, 30, 0, 255, 0, 255);
    PIXEL(p, 40, 30, 0, 0, 255, 255);
    PIXEL(p, 56, 30, 255, 255, 0, 255);
}

TEST(constant_offsets) {
    P<ID3D11DeviceContext1> one;
    OK(context->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&one)));
    auto t = target();
    drawInto(t);
    setFull("constant");
    std::vector<float> all(4 * 64);
    all[4 * 32 + 1] = all[4 * 32 + 3] = 1;
    auto c = buffer(all, D3D11_BIND_CONSTANT_BUFFER);
    ID3D11Buffer* b = c;
    UINT first = 32, count = 16;
    one->PSSetConstantBuffers1(0, 1, &b, &first, &count);
    context->Draw(3, 0);
    PIXEL(look(t.texture), 9, 9, 0, 255, 0, 255);
    P<ID3D11Buffer> back;
    UINT f = 0, n = 0;
    one->PSGetConstantBuffers1(0, 1, &back, &f, &n);
    CHECK(back == c && f == 32 && n == 16);
}

// Each draw covers its own of 64 squares, so that all of them are to be seen in the end.
static void square(int n) {
    D3D11_VIEWPORT v = {float(n % 8 * 8), float(n / 8 * 8), 8, 8, 0, 1};
    context->RSSetViewports(1, &v);
}
static void put(ID3D11Buffer* b, const void* data, size_t size) {
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(context->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return FAIL("cannot be written");
    memcpy(m.pData, data, size);
    context->Unmap(b, 0);
}

// More buffers of numbers than a chip can have told anew with each draw, all of them changing, for two
// shaders that take different ones, and textures that come and go.
TEST(numbers_and_textures) {
    static const char* source = R"(
        cbuffer A : register(b0) { float4 a; }; cbuffer B : register(b1) { float4 b; }; cbuffer C : register(b2) { float4 c; };
        cbuffer D : register(b3) { float4 d; }; cbuffer E : register(b4) { float4 e; }; cbuffer F : register(b5) { float4 f; };
        cbuffer G : register(b6) { float4 g; }; cbuffer H : register(b7) { float4 h; }; cbuffer I : register(b8) { float4 i; };
        cbuffer J : register(b9) { float4 j; }; cbuffer K : register(b10) { float4 k; }; cbuffer L : register(b11) { float4 l; };
        Texture2D one : register(t0); Texture2D two : register(t3); StructuredBuffer<float> raw : register(t5); SamplerState s;
        float4 many(float4 p : SV_Position, float4 color : COLOR, float2 t : TEXCOORD) : SV_Target {
            float4 sum = a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10 + k * 11 + l * 12;
            return float4(sum.x / 255, one.Sample(s, t).g, two.Sample(s, t).b, raw[1]);
        }
        float4 few(float4 p : SV_Position, float4 color : COLOR, float2 t : TEXCOORD) : SV_Target { return float4(d.x / 64, two.Sample(s, t).b, raw[0], 1); })";
    auto t = target();
    drawInto(t);
    setFull("ps");
    auto many = pixelShader(source, "many"), few = pixelShader(source, "few");
    P<ID3D11Buffer> numbers[12];
    ID3D11Buffer* bound[12];
    for (int k = 0; k < 12; k++) {
        numbers[k] = buffer(nullptr, 16, D3D11_BIND_CONSTANT_BUFFER, k % 3 == 2 ? D3D11_USAGE_DEFAULT : D3D11_USAGE_DYNAMIC);
        bound[k] = numbers[k];
    }
    context->PSSetConstantBuffers(0, 12, bound);
    // Begins where no chip lets a buffer begin.
    auto raw = buffer(std::vector<float>{9, 9, 9, 0.25f, 0.5f, 9}, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED);
    D3D11_SHADER_RESOURCE_VIEW_DESC part = {DXGI_FORMAT_UNKNOWN, D3D11_SRV_DIMENSION_BUFFER, {}};
    part.Buffer.FirstElement = 3;
    part.Buffer.NumElements = 2;
    P<ID3D11ShaderResourceView> view;
    OK(device->CreateShaderResourceView(raw, &part, &view));
    ID3D11ShaderResourceView* seen = view;
    context->PSSetShaderResources(5, 1, &seen);
    auto textured = [&](int n) {
        // Gone again as soon as nothing holds it: the next may well get the same handle.
        const uint8_t texel[4] = {0, uint8_t(n * 3), uint8_t(200 - n * 2), 255};
        D3D11_TEXTURE2D_DESC d = {1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA data = {texel, 4, 4};
        P<ID3D11Texture2D> texture;
        P<ID3D11ShaderResourceView> v;
        if (FAILED(device->CreateTexture2D(&d, &data, &texture)) || FAILED(device->CreateShaderResourceView(texture, nullptr, &v))) FAIL("no texture");
        return v;
    };
    P<ID3D11ShaderResourceView> kept[2] = {textured(0), textured(1)};
    int shown[64][4];
    for (int round = 0; round < 3; round++) {
        clear(t, 0, 0, 0, 0);
        for (int n = 0; n < 64; n++) {
            square(n);
            float sum = 0, fourth = 0;
            for (int k = 0; k < 12; k++) {
                const float v[4] = {float((n * (k + 1) + round) % 4)};
                if (k % 3 == 2) context->UpdateSubresource(numbers[k], 0, nullptr, v, 0, 0);
                else put(numbers[k], v, sizeof v);
                sum += v[0] * float(k + 1);
                if (k == 3) fourth = v[0];
            }
            // The same two in turn, and now and then another.
            const int which = n % 5 == 4 ? n : n & 1;
            P<ID3D11ShaderResourceView> now = n % 5 == 4 ? textured(n) : kept[n & 1];
            ID3D11ShaderResourceView* v = now;
            context->PSSetShaderResources(n % 3 ? 0 : 3, 1, &v);
            context->PSSetShaderResources(n % 3 ? 3 : 0, 1, &v);
            const bool all = n % 7 < 5;
            context->PSSetShader(all ? many : few, nullptr, 0);
            context->Draw(3, 0);
            const int green = which * 3, blue = 200 - which * 2;
            const int wanted[4] = {int(all ? sum : fourth * 255 / 64 + 0.5f), all ? green : blue, all ? blue : 64, all ? 128 : 255};
            memcpy(shown[n], wanted, sizeof wanted);
        }
        auto p = look(t.texture);
        for (int n = 0; n < 64; n++) PIXEL(p, UINT(n % 8 * 8 + 4), UINT(n / 8 * 8 + 4), shown[n][0], shown[n][1], shown[n][2], shown[n][3]);
    }
}

// What was written into a buffer stays there, however many others of its size are written anew meanwhile,
// and a list that is carried out late does not take away the place the game goes on writing to.
TEST(places_of_buffers) {
    auto t = target();
    drawInto(t);
    setFull("constant");
    clear(t, 0, 0, 0, 0);
    P<ID3D11Buffer> all[64];
    auto color = [](int n) { return std::vector<float>{float(n) / 255, float(255 - n) / 255, float(n * 2) / 255, 1, 0, 0, 0, 0}; };
    for (int n = 0; n < 64; n++) {
        all[n] = buffer(nullptr, 32, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC);
        put(all[n], color(n).data(), 32);
    }
    auto busy = buffer(nullptr, 32, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC);
    for (int n = 0; n < 2000; n++) {
        put(busy, color(200).data(), 32);
        if (n % 500 == 499) context->Flush();
    }
    for (int n = 0; n < 64; n++) {
        square(n);
        setConstants(all[n]);
        context->Draw(3, 0);
    }
    auto p = look(t.texture);
    for (int n = 0; n < 64; n++) PIXEL(p, UINT(n % 8 * 8 + 4), UINT(n / 8 * 8 + 4), n, 255 - n, n * 2, 255, 0);

    P<ID3D11DeviceContext> late;
    OK(device->CreateDeferredContext(0, &late));
    D3D11_MAPPED_SUBRESOURCE m;
    OK(late->Map(busy, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
    memcpy(m.pData, color(10).data(), 32);
    late->Unmap(busy, 0);
    P<ID3D11CommandList> list;
    OK(late->FinishCommandList(FALSE, &list));
    context->ExecuteCommandList(list, TRUE);
    context->Flush();
    // Others take the places that have become free, and must not find anybody in them.
    P<ID3D11Buffer> others[24];
    for (int n = 0; n < 24; n++) {
        others[n] = buffer(nullptr, 32, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC);
        put(others[n], color(100 + n).data(), 32);
    }
    OK(context->Map(busy, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m));
    memcpy(m.pData, color(50).data(), 32);
    context->Unmap(busy, 0);
    drawInto(t);
    for (int n = 0; n < 24; n++) {
        square(n);
        setConstants(others[n]);
        context->Draw(3, 0);
    }
    p = look(t.texture);
    for (int n = 0; n < 24; n++) PIXEL(p, UINT(n % 8 * 8 + 4), UINT(n / 8 * 8 + 4), 100 + n, 155 - n, 200 + n * 2, 255, 0);
}

TEST(indices_and_no_overwrite) {
    auto t = target();
    clear(t, 0, 0, 0, 1);
    drawInto(t);
    setBasic();
    auto c = buffer(std::vector<float>(8), D3D11_BIND_CONSTANT_BUFFER);
    setConstants(c);
    auto v = buffer(nullptr, sizeof(Vertex) * 8, D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_DYNAMIC);
    auto i16 = buffer(std::vector<uint16_t>{9, 9, 0, 1, 2, 2, 1, 3}, D3D11_BIND_INDEX_BUFFER);
    auto i32 = buffer(std::vector<uint32_t>{0, 1, 2, 2, 1, 3}, D3D11_BIND_INDEX_BUFFER);
    setVertices(v);
    for (int half = 0; half < 2; half++) {
        D3D11_MAPPED_SUBRESOURCE m;
        OK(context->Map(v, 0, half ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &m));
        auto q = quad(half ? 0.f : -1.f, 1, half ? 1.f : 0.f, -1, 0.5f, half ? 0.f : 1.f, half ? 1.f : 0.f, 0, 1);
        Vertex four[] = {q[0], q[1], q[2], q[5]};
        memcpy(static_cast<Vertex*>(m.pData) + half * 4, four, sizeof four);
        context->Unmap(v, 0);
        if (half) context->IASetIndexBuffer(i32, DXGI_FORMAT_R32_UINT, 0);
        else context->IASetIndexBuffer(i16, DXGI_FORMAT_R16_UINT, 4);
        context->DrawIndexed(6, 0, half * 4);
    }
    auto p = look(t.texture);
    PIXEL(p, 10, 50, 255, 0, 0, 255);
    PIXEL(p, 50, 50, 0, 255, 0, 255);
}

TEST(strips_with_cuts) {
    auto t = target();
    clear(t, 0, 0, 0, 1);
    drawInto(t);
    setBasic();
    auto c = buffer(std::vector<float>(8), D3D11_BIND_CONSTANT_BUFFER);
    setConstants(c);
    std::vector<Vertex> v;
    for (float x : {-1.f, 0.5f}) {
        auto q = quad(x, 1, x + 0.5f, -1, 0.5f, 1, 1, 1, 1);
        v.insert(v.end(), {q[0], q[1], q[2], q[5]});
    }
    auto vb = buffer(v, D3D11_BIND_VERTEX_BUFFER);
    auto ib = buffer(std::vector<uint16_t>{0, 1, 2, 3, 0xFFFF, 4, 5, 6, 7, 0xFFFF}, D3D11_BIND_INDEX_BUFFER);
    setVertices(vb);
    context->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    context->DrawIndexed(9, 0, 0);
    auto p = look(t.texture);
    PIXEL(p, 8, 30, 255, 255, 255, 255);
    PIXEL(p, 32, 30, 0, 0, 0, 255);
    PIXEL(p, 56, 30, 255, 255, 255, 255);
}

TEST(instances) {
    const char* source = R"(
        struct V { float4 p : SV_Position; float4 c : COLOR; };
        V vs(float2 p : POSITION, float2 at : AT, float4 c : COLOR, float4 none : MISSING, uint i : SV_InstanceID) {
            V v; v.p = float4(p * 0.25 + at + float2(0, i * 0.5), 0.5, 1); v.c = c + none; return v; }
        float4 ps(V v) : SV_Target { return v.c; })";
    auto t = target();
    clear(t, 0, 0, 0, 1);
    drawInto(t);
    P<ID3DBlob> code;
    auto vs = vertexShader(source, "vs", &code);
    auto ps = pixelShader(source);
    if (!code) return;
    D3D11_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"AT", 0, DXGI_FORMAT_R32G32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 2, 0, D3D11_INPUT_PER_INSTANCE_DATA, 2},
        {"MISSING", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 3, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    P<ID3D11InputLayout> layout;
    OK(device->CreateInputLayout(elements, 4, code->GetBufferPointer(), code->GetBufferSize(), &layout));
    auto corners = buffer(std::vector<float>{-1, 1, 1, 1, -1, -1, 1, -1}, D3D11_BIND_VERTEX_BUFFER);
    auto places = buffer(std::vector<float>{0, 0, 9, 9, -0.75f, -0.75f, -0.25f, -0.75f, 0.25f, -0.75f, 0.75f, -0.75f}, D3D11_BIND_VERTEX_BUFFER);
    auto colors = buffer(std::vector<uint32_t>{0xFFFFFFFF, 0xFFFFFFFF, 0xFF00FF00, 0xFFFF0000}, D3D11_BIND_VERTEX_BUFFER);
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetInputLayout(layout);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    setVertices(corners, 8, 0, 0);
    setVertices(places, 8, 0, 1);
    setVertices(colors, 4, 0, 2);
    // Both from the third on; each colour serves two.
    context->DrawInstanced(4, 4, 0, 2);
    auto p = look(t.texture);
    // SV_InstanceID begins at zero whatever the first instance is.
    PIXEL(p, 8, 56, 0, 255, 0, 255);
    PIXEL(p, 24, 40, 0, 255, 0, 255);
    PIXEL(p, 40, 24, 0, 0, 255, 255);
    PIXEL(p, 56, 8, 0, 0, 255, 255);
    PIXEL(p, 56, 56, 0, 0, 0, 255);
}

static P<ID3D11SamplerState> sampler(D3D11_FILTER filter, D3D11_TEXTURE_ADDRESS_MODE mode, float border = 0, D3D11_COMPARISON_FUNC compare = D3D11_COMPARISON_NEVER) {
    D3D11_SAMPLER_DESC d = {filter, mode, mode, mode, 0, 1, compare, {border, border, border, 1}, 0, D3D11_FLOAT32_MAX};
    P<ID3D11SamplerState> s;
    if (FAILED(device->CreateSamplerState(&d, &s))) FAIL("no sampler");
    return s;
}

TEST(textures) {
    auto t = target(4, 4);
    drawInto(t);
    setFull("sampled");
    uint32_t top[16], small[4] = {0xFF808080, 0xFF808080, 0xFF808080, 0xFF808080}, one = 0xFF404040;
    for (uint32_t i = 0; i < 16; i++) top[i] = 0xFF000000 | i * 16 | (i % 4 * 64) << 8;
    D3D11_SUBRESOURCE_DATA data[] = {{top, 16, 0}, {small, 8, 0}, {&one, 4, 0}};
    D3D11_TEXTURE2D_DESC d = {4, 4, 3, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    P<ID3D11Texture2D> texture;
    P<ID3D11ShaderResourceView> view;
    OK(device->CreateTexture2D(&d, data, &texture));
    OK(device->CreateShaderResourceView(texture, nullptr, &view));
    ID3D11ShaderResourceView* v = view;
    auto s = sampler(D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP);
    ID3D11SamplerState* sp = s;
    context->PSSetShaderResources(0, 1, &v);
    context->PSSetSamplers(0, 1, &sp);
    context->Draw(3, 0);
    auto p = look(t.texture);
    for (UINT y = 0; y < 4; y++)
        for (UINT x = 0; x < 4; x++) PIXEL(p, x, y, int((y * 4 + x) * 16), int(x * 64), 0, 255);
    // A part of it anew, from rows that are further apart.
    uint32_t part[2 * 5];
    std::fill_n(part, 10, 0u);
    part[0] = part[1] = part[5] = part[6] = 0xFFFFFFFF;
    D3D11_BOX box = {1, 1, 0, 3, 3, 1};
    context->UpdateSubresource(texture, 0, &box, part, 20, 0);
    context->Draw(3, 0);
    p = look(t.texture);
    PIXEL(p, 0, 0, 0, 0, 0, 255);
    PIXEL(p, 1, 1, 255, 255, 255, 255);
    PIXEL(p, 2, 2, 255, 255, 255, 255);
    PIXEL(p, 3, 3, 240, 192, 0, 255);
    // The next mip, through a view that has only that.
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = d.Format;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D = {1, 1};
    OK(device->CreateShaderResourceView(texture, &sd, &view));
    v = view;
    context->PSSetShaderResources(0, 1, &v);
    context->Draw(3, 0);
    PIXEL(look(t.texture), 2, 2, 128, 128, 128, 255);
}

TEST(dynamic_texture) {
    auto t = target(4, 4);
    drawInto(t);
    setFull("loaded");
    D3D11_TEXTURE2D_DESC d = {4, 4, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, 0};
    P<ID3D11Texture2D> texture;
    P<ID3D11ShaderResourceView> view;
    OK(device->CreateTexture2D(&d, nullptr, &texture));
    OK(device->CreateShaderResourceView(texture, nullptr, &view));
    ID3D11ShaderResourceView* v = view;
    context->PSSetShaderResources(0, 1, &v);
    for (uint32_t round = 0; round < 3; round++) {
        D3D11_MAPPED_SUBRESOURCE m;
        OK(context->Map(texture, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
        for (uint32_t y = 0; y < 4; y++)
            for (uint32_t x = 0; x < 4; x++) reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(m.pData) + y * m.RowPitch)[x] = 0xFF000000 | (x * 50) << 16 | (y * 50) << 8 | round * 100;
        context->Unmap(texture, 0);
        context->Draw(3, 0);
        PIXEL(look(t.texture), 3, 2, 150, 100, int(round * 100), 255);
    }
}

TEST(texture_kinds) {
    const char* source = R"(
        Texture1D<float4> one : register(t0); Texture2DArray<float4> layers : register(t1); Texture3D<float4> volume : register(t2);
        TextureCube<float4> cube : register(t3); Texture2D<uint4> whole : register(t4); Texture2D<float4> two : register(t5);
        SamplerState point_ : register(s0); SamplerState edge : register(s1);
        RWStructuredBuffer<float4> o : register(u0);
        [numthreads(1, 1, 1)] void cs() {
            o[0] = one.SampleLevel(point_, 0.75, 0);
            o[1] = layers.SampleLevel(point_, float3(0.25, 0.25, 2), 0);
            o[2] = volume.SampleLevel(point_, float3(0.25, 0.25, 0.75), 0);
            o[3] = cube.SampleLevel(point_, float3(0, -1, 0), 0);
            o[4] = whole.Load(int3(1, 0, 0));
            o[5] = two.SampleLevel(edge, float2(-1, 0.5), 0);
            uint w, h, n, l; layers.GetDimensions(0, w, h, n, l); o[6] = float4(w, h, n, l);
            o[7] = two.GatherRed(point_, float2(0.5, 0.5));
            o[8] = two.SampleLevel(point_, float2(0.25, 0.25), 0, int2(1, 0));
            o[9] = two.GatherGreen(point_, float2(0.5, 0.5));
            uint wx, wy, wl; two.GetDimensions(0, wx, wy, wl); o[10] = float4(wx, wy, wl, 0);
        })";
    auto cs = computeShader(source);
    auto out = buffer(nullptr, 16 * 11, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
    P<ID3D11UnorderedAccessView> uav;
    OK(device->CreateUnorderedAccessView(out, nullptr, &uav));
    P<ID3D11ShaderResourceView> views[6];
    {
        uint32_t texels[] = {0xFF000001, 0xFF000002};
        D3D11_TEXTURE1D_DESC d = {2, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA from = {texels, 8, 0};
        P<ID3D11Texture1D> t;
        OK(device->CreateTexture1D(&d, &from, &t));
        OK(device->CreateShaderResourceView(t, nullptr, &views[0]));
    }
    for (int cube = 0; cube < 2; cube++) {
        std::vector<uint32_t> texels(6 * 4);
        D3D11_SUBRESOURCE_DATA from[6];
        for (uint32_t i = 0; i < 6; i++) {
            std::fill_n(&texels[i * 4], 4, 0xFF000000 | (i * 10 + 5));
            from[i] = {&texels[i * 4], 8, 0};
        }
        D3D11_TEXTURE2D_DESC d = {2, 2, 1, 6, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,
                                  cube ? UINT(D3D11_RESOURCE_MISC_TEXTURECUBE) : 0};
        P<ID3D11Texture2D> t;
        OK(device->CreateTexture2D(&d, from, &t));
        OK(device->CreateShaderResourceView(t, nullptr, &views[cube ? 3 : 1]));
    }
    {
        uint32_t texels[8] = {1, 1, 1, 1, 7, 7, 7, 7};
        D3D11_TEXTURE3D_DESC d = {2, 2, 2, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA from = {texels, 8, 16};
        P<ID3D11Texture3D> t;
        OK(device->CreateTexture3D(&d, &from, &t));
        OK(device->CreateShaderResourceView(t, nullptr, &views[2]));
    }
    {
        uint16_t texels[] = {1, 2, 3, 4, 50000, 6, 7, 8};
        D3D11_TEXTURE2D_DESC d = {2, 1, 1, 1, DXGI_FORMAT_R16G16B16A16_UINT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA from = {texels, 16, 0};
        P<ID3D11Texture2D> t;
        OK(device->CreateTexture2D(&d, &from, &t));
        OK(device->CreateShaderResourceView(t, nullptr, &views[4]));
    }
    {
        float texels[] = {1, 10, 2, 20, 3, 30, 4, 40};
        D3D11_TEXTURE2D_DESC d = {2, 2, 1, 1, DXGI_FORMAT_R32G32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA from = {texels, 16, 0};
        P<ID3D11Texture2D> t;
        OK(device->CreateTexture2D(&d, &from, &t));
        OK(device->CreateShaderResourceView(t, nullptr, &views[5]));
    }
    ID3D11ShaderResourceView* all[6];
    for (int i = 0; i < 6; i++) all[i] = views[i];
    ID3D11UnorderedAccessView* u = uav;
    auto near = sampler(D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_WRAP), edge = sampler(D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_BORDER, 0.75f);
    ID3D11SamplerState* samplers[] = {near, edge};
    context->CSSetShader(cs, nullptr, 0);
    context->CSSetShaderResources(0, 6, all);
    context->CSSetSamplers(0, 2, samplers);
    context->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
    context->Dispatch(1, 1, 1);
    auto o = contents<float>(out);
    float want[11][4] = {{2 / 255.f, 0, 0, 1}, {25 / 255.f, 0, 0, 1}, {7 / 255.f, 0, 0, 0}, {35 / 255.f, 0, 0, 1}, {50000, 6, 7, 8}, {0.75f, 0.75f, 0, 1},
                         {2, 2, 6, 1}, {3, 4, 2, 1}, {2, 20, 0, 1}, {30, 40, 20, 10}, {2, 2, 1, 0}};
    for (int i = 0; i < 11; i++)
        for (int c = 0; c < 4; c++)
            if (std::abs(o[i * 4 + c] - want[i][c]) > 0.002f) FAIL("sample %d, part %d is %g, not %g", i, c, o[i * 4 + c], want[i][c]);
}

TEST(compressed_texture) {
    auto t = target(8, 8);
    drawInto(t);
    setFull("loaded");
    // Blocks of one colour each: red, green, blue, white.
    uint16_t colors[] = {0xF800, 0x07E0, 0x001F, 0xFFFF};
    uint8_t blocks[4][8] = {};
    for (int i = 0; i < 4; i++) memcpy(blocks[i], &colors[i], 2);
    uint8_t last[8] = {};
    D3D11_SUBRESOURCE_DATA from[] = {{blocks, 16, 0}, {blocks[1], 8, 0}, {last, 8, 0}, {last, 8, 0}};
    D3D11_TEXTURE2D_DESC d = {8, 8, 4, 1, DXGI_FORMAT_BC1_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    P<ID3D11Texture2D> texture;
    P<ID3D11ShaderResourceView> view;
    OK(device->CreateTexture2D(&d, from, &texture));
    OK(device->CreateShaderResourceView(texture, nullptr, &view));
    ID3D11ShaderResourceView* v = view;
    context->PSSetShaderResources(0, 1, &v);
    context->Draw(3, 0);
    auto p = look(t.texture);
    PIXEL(p, 0, 0, 255, 0, 0, 255);
    PIXEL(p, 7, 3, 0, 255, 0, 255);
    PIXEL(p, 3, 7, 0, 0, 255, 255);
    PIXEL(p, 7, 7, 255, 255, 255, 255);
    // One block anew, by way of a staging texture.
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    P<ID3D11Texture2D> staging;
    OK(device->CreateTexture2D(&d, nullptr, &staging));
    D3D11_MAPPED_SUBRESOURCE m;
    OK(context->Map(staging, 0, D3D11_MAP_WRITE, 0, &m));
    memcpy(static_cast<uint8_t*>(m.pData) + m.RowPitch + 8, blocks[0], 8);
    context->Unmap(staging, 0);
    D3D11_BOX box = {4, 4, 0, 8, 8, 1};
    context->CopySubresourceRegion(texture, 0, 0, 4, 0, staging, 0, &box);
    context->Draw(3, 0);
    p = look(t.texture);
    PIXEL(p, 3, 7, 255, 0, 0, 255);
    PIXEL(p, 7, 7, 255, 255, 255, 255);
}

struct Depth {
    P<ID3D11Texture2D> texture;
    P<ID3D11DepthStencilView> view;
    P<ID3D11ShaderResourceView> read;
};
static Depth depth(UINT size = 64, UINT samples = 1) {
    Depth z;
    D3D11_TEXTURE2D_DESC d = {size, size, 1, 1, DXGI_FORMAT_R24G8_TYPELESS, {samples, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_DEPTH_STENCIL_VIEW_DESC vd = {};
    vd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    vd.ViewDimension = samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    sd.ViewDimension = samples > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
    if (samples == 1) sd.Texture2D.MipLevels = 1;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &z.texture)) || FAILED(device->CreateDepthStencilView(z.texture, &vd, &z.view)) ||
        FAILED(device->CreateShaderResourceView(z.texture, &sd, &z.read)))
        FAIL("no depth");
    return z;
}

TEST(depth_and_stencil) {
    auto t = target();
    auto z = depth();
    clear(t, 0, 0, 0, 1);
    context->ClearDepthStencilView(z.view, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.6f, 3);
    drawInto(t, z.view);
    setBasic();
    auto c = buffer(std::vector<float>(8), D3D11_BIND_CONSTANT_BUFFER);
    setConstants(c);
    auto near = buffer(quad(-1, 1, 0, -1, 0.3f, 1, 0, 0, 1), D3D11_BIND_VERTEX_BUFFER);
    auto middle = buffer(quad(-1, 1, 1, -1, 0.5f, 0, 1, 0, 1), D3D11_BIND_VERTEX_BUFFER);
    auto far_ = buffer(quad(-1, 1, 1, -1, 0.7f, 0, 0, 1, 1), D3D11_BIND_VERTEX_BUFFER);
    for (ID3D11Buffer* b : {(ID3D11Buffer*)near, (ID3D11Buffer*)middle, (ID3D11Buffer*)far_}) {
        setVertices(b);
        context->Draw(6, 0);
    }
    auto p = look(t.texture);
    PIXEL(p, 10, 10, 255, 0, 0, 255);
    PIXEL(p, 50, 10, 0, 255, 0, 255);
    // Where the stencil is 3 it becomes 4, and there nothing more is drawn.
    D3D11_DEPTH_STENCIL_DESC d = {FALSE, D3D11_DEPTH_WRITE_MASK_ZERO, D3D11_COMPARISON_ALWAYS, TRUE, 0xFF, 0xFF,
                                  {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_INCR, D3D11_COMPARISON_EQUAL},
                                  {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_INCR, D3D11_COMPARISON_EQUAL}};
    P<ID3D11DepthStencilState> state;
    OK(device->CreateDepthStencilState(&d, &state));
    context->OMSetDepthStencilState(state, 3);
    setVertices(near);
    context->Draw(6, 0);
    setVertices(far_);
    context->Draw(6, 0);
    p = look(t.texture);
    PIXEL(p, 10, 10, 255, 0, 0, 255);
    PIXEL(p, 50, 10, 0, 0, 255, 255);
    // Depth read back in a shader.
    auto shown = target(64, 64, DXGI_FORMAT_R32_FLOAT);
    drawInto(shown);
    setFull("loaded");
    ID3D11ShaderResourceView* v = z.read;
    context->PSSetShaderResources(0, 1, &v);
    context->Draw(3, 0);
    p = look(shown.texture);
    CHECK(std::abs(p.at<float>(10, 10) - 0.3f) < 0.001f);
    CHECK(std::abs(p.at<float>(50, 10) - 0.5f) < 0.001f);
}

TEST(depth_compared_in_shader) {
    const char* source = R"(
        Texture2D<float> z : register(t0); SamplerComparisonState s : register(s0);
        float4 ps(float4 p : SV_Position) : SV_Target { return float4(z.SampleCmpLevelZero(s, p.xy / 64, 0.4), z.SampleCmp(s, p.xy / 64, 0.6), z.GatherCmp(s, p.xy / 64, 0.4).x, 1); })";
    auto t = target();
    auto z = depth();
    context->ClearDepthStencilView(z.view, D3D11_CLEAR_DEPTH, 0.5f, 0);
    drawInto(t);
    setFull("ps");
    auto ps = pixelShader(source);
    context->PSSetShader(ps, nullptr, 0);
    ID3D11ShaderResourceView* v = z.read;
    auto s = sampler(D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, 0, D3D11_COMPARISON_LESS_EQUAL);
    ID3D11SamplerState* sp = s;
    context->PSSetShaderResources(0, 1, &v);
    context->PSSetSamplers(0, 1, &sp);
    context->Draw(3, 0);
    PIXEL(look(t.texture), 20, 20, 255, 0, 255, 255);
}

TEST(blending) {
    auto t = target();
    clear(t, 0, 0, 1, 1);
    drawInto(t);
    setBasic();
    auto c = buffer(std::vector<float>(8), D3D11_BIND_CONSTANT_BUFFER);
    setConstants(c);
    D3D11_BLEND_DESC d = {};
    d.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 15};
    P<ID3D11BlendState> state, again;
    OK(device->CreateBlendState(&d, &state));
    OK(device->CreateBlendState(&d, &again));
    CHECK(state == again);
    context->OMSetBlendState(state, nullptr, ~0u);
    auto v = buffer(quad(-1, 1, 1, -1, 0.5f, 1, 0, 0, 0.25f), D3D11_BIND_VERTEX_BUFFER);
    setVertices(v);
    context->Draw(6, 0);
    PIXEL(look(t.texture), 5, 5, 64, 0, 191, 64);
    // Only green gets through, by the constant factor.
    d.RenderTarget[0] = {TRUE, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_GREEN};
    OK(device->CreateBlendState(&d, &state));
    float factor[] = {0.5f, 0.5f, 0.5f, 0.5f};
    context->OMSetBlendState(state, factor, ~0u);
    v = buffer(quad(-1, 1, 1, -1, 0.5f, 1, 1, 1, 1), D3D11_BIND_VERTEX_BUFFER);
    setVertices(v);
    context->Draw(6, 0);
    PIXEL(look(t.texture), 5, 5, 64, 128, 191, 64);
    // Two colours out of one shader, the second as a factor.
    const char* two = "struct O { float4 a : SV_Target0; float4 b : SV_Target1; }; O ps() { O o; o.a = float4(1, 1, 1, 1); o.b = float4(0.25, 0.5, 0.75, 1); return o; }";
    d.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC1_COLOR, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 15};
    OK(device->CreateBlendState(&d, &state));
    context->OMSetBlendState(state, nullptr, ~0u);
    auto ps = pixelShader(two);
    context->PSSetShader(ps, nullptr, 0);
    context->Draw(6, 0);
    PIXEL(look(t.texture), 5, 5, 64, 128, 191, 255);
}

TEST(several_targets) {
    const char* source = R"(struct O { float4 a : SV_Target0; float2 b : SV_Target1; uint c : SV_Target3; };
        O ps(float4 p : SV_Position) { O o; o.a = float4(1, 0, 0, 1); o.b = p.xy; o.c = uint(p.x) * 1000; return o; })";
    auto a = target(), b = target(64, 64, DXGI_FORMAT_R16G16_FLOAT), none = target(), c = target(64, 64, DXGI_FORMAT_R32_UINT);
    clear(none, 0, 1, 0, 1);
    drawInto(a);
    ID3D11RenderTargetView* views[] = {a.view, b.view, none.view, c.view};
    context->OMSetRenderTargets(4, views, nullptr);
    setFull("ps");
    auto ps = pixelShader(source);
    context->PSSetShader(ps, nullptr, 0);
    context->Draw(3, 0);
    PIXEL(look(a.texture), 9, 9, 255, 0, 0, 255);
    PIXEL(look(none.texture), 9, 9, 0, 255, 0, 255);
    CHECK(look(c.texture).at<uint32_t>(7, 3) == 7000);
    CHECK(look(b.texture).at<uint16_t>(0, 0) == 0x3800);  // a half
}

TEST(brighter_formats) {
    auto t = target(4, 4, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    clear(t, 0.5f, 0, 0, 0.5f);
    PIXEL(look(t.texture), 1, 1, 188, 0, 0, 128);
    drawInto(t);
    setFull("constant");
    auto c = buffer(std::vector<float>{0.25f, 0.5f, 1, 1, 0, 0, 0, 0}, D3D11_BIND_CONSTANT_BUFFER);
    setConstants(c);
    context->Draw(3, 0);
    PIXEL(look(t.texture), 1, 1, 137, 188, 255, 255);
    // One texture looked at both ways.
    D3D11_TEXTURE2D_DESC d = {4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    Target both;
    OK(device->CreateTexture2D(&d, nullptr, &both.texture));
    D3D11_RENDER_TARGET_VIEW_DESC vd = {};
    vd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    vd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    OK(device->CreateRenderTargetView(both.texture, &vd, &both.view));
    clear(both, 188 / 255.f, 0, 0, 1);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    OK(device->CreateShaderResourceView(both.texture, &sd, &both.read));
    auto o = target(4, 4);
    drawInto(o);
    setFull("loaded");
    ID3D11ShaderResourceView* v = both.read;
    context->PSSetShaderResources(0, 1, &v);
    context->Draw(3, 0);
    PIXEL(look(o.texture), 1, 1, 128, 0, 0, 255);
}

TEST(drawn_and_then_read) {
    // Each round reads what the one before has drawn.
    Target t[2] = {target(), target()};
    clear(t[0], 0, 0, 0, 1);
    const char* source = "Texture2D t : register(t0); float4 ps(float4 p : SV_Position) : SV_Target { return t.Load(int3(p.xy, 0)) + float4(10 / 255.0, 0, 0, 0); }";
    setFull("ps");
    auto ps = pixelShader(source);
    context->PSSetShader(ps, nullptr, 0);
    for (int i = 0; i < 10; i++) {
        // It is bound for reading while still bound for drawing: Direct3D lets go of that by itself.
        drawInto(t[1 - i % 2]);
        ID3D11ShaderResourceView* v = t[i % 2].read;
        context->PSSetShaderResources(0, 1, &v);
        context->Draw(3, 0);
    }
    PIXEL(look(t[0].texture), 30, 30, 100, 0, 0, 255, 6);
    // What is drawn into cannot be read: the slot is empty.
    ID3D11ShaderResourceView* v = t[0].read;
    drawInto(t[0]);
    context->PSSetShaderResources(0, 1, &v);
    P<ID3D11ShaderResourceView> now;
    context->PSGetShaderResources(0, 1, &now);
    CHECK(!now);
}

TEST(samples) {
    auto many = target(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, 4), one = target();
    clear(many, 0, 0, 0, 1);
    drawInto(many);
    setBasic();
    auto c = buffer(std::vector<float>(8), D3D11_BIND_CONSTANT_BUFFER);
    setConstants(c);
    // Its edge lies in the middle of a column of pixels.
    auto v = buffer(quad(-1, 1, 1 / 64.f, -1, 0.5f, 1, 1, 1, 1), D3D11_BIND_VERTEX_BUFFER);
    setVertices(v);
    context->Draw(6, 0);
    context->ResolveSubresource(one.texture, 0, many.texture, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    auto p = look(one.texture);
    PIXEL(p, 20, 20, 255, 255, 255, 255);
    PIXEL(p, 32, 20, 128, 128, 128, 255);
    PIXEL(p, 40, 20, 0, 0, 0, 255);
    // Each sample by itself.
    const char* source = R"(Texture2DMS<float4> t : register(t0);
        float4 ps(float4 p : SV_Position) : SV_Target { uint w, h, n; t.GetDimensions(w, h, n); float s = 0; for (uint i = 0; i < n; i++) s += t.Load(int2(p.xy), i).r; return float4(s / 8, n / 255.0, 0, 1); })";
    drawInto(one);
    setFull("ps");
    auto ps = pixelShader(source);
    context->PSSetShader(ps, nullptr, 0);
    ID3D11ShaderResourceView* r = many.read;
    context->PSSetShaderResources(0, 1, &r);
    context->Draw(3, 0);
    p = look(one.texture);
    PIXEL(p, 20, 20, 128, 4, 0, 255);
    PIXEL(p, 32, 20, 64, 4, 0, 255);
}

TEST(geometry_shader) {
    const char* source = R"(
        struct V { float4 p : SV_Position; float4 c : COLOR; };
        V vs(uint id : SV_VertexID) { V v; v.p = float4(id ? 0.5 : -0.5, 0, 0.5, 1); v.c = id ? float4(0, 1, 0, 1) : float4(1, 0, 0, 1); return v; }
        [maxvertexcount(4)] void gs(point V i[1], uint id : SV_PrimitiveID, inout TriangleStream<V> s) {
            for (uint n = 0; n < 4; n++) { V v = i[0]; v.p.xy += float2(n & 1 ? 0.25 : -0.25, n & 2 ? -0.25 : 0.25); if (id) v.c.b = 1; s.Append(v); } }
        float4 ps(V v) : SV_Target { return v.c; })";
    auto code = compile(source, "gs", "gs_5_0");
    if (!code) return;
    P<ID3D11GeometryShader> gs;
    OK(device->CreateGeometryShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &gs));
    auto t = target();
    clear(t, 0, 0, 0, 1);
    drawInto(t);
    auto vs = vertexShader(source);
    auto ps = pixelShader(source);
    context->VSSetShader(vs, nullptr, 0);
    context->GSSetShader(gs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    context->Draw(2, 0);
    auto p = look(t.texture);
    PIXEL(p, 16, 32, 255, 0, 0, 255);
    PIXEL(p, 48, 32, 0, 255, 255, 255);
    PIXEL(p, 32, 32, 0, 0, 0, 255);
    PIXEL(p, 16, 10, 0, 0, 0, 255);
}

TEST(tessellation) {
    const char* source = R"(
        struct V { float2 p : POSITION; }; struct F { float e[4] : SV_TessFactor; float i[2] : SV_InsideTessFactor; float tint : TINT; };
        struct O { float4 p : SV_Position; float4 c : COLOR; };
        V vs(uint id : SV_VertexID) { V v; v.p = float2(id & 1 ? 0.5 : -0.5, id & 2 ? -0.5 : 0.5); return v; }
        F patch(InputPatch<V, 4> v, uint id : SV_PrimitiveID) { F f; f.e[0] = f.e[1] = f.e[2] = f.e[3] = 4; f.i[0] = f.i[1] = 4; f.tint = 0.5; return f; }
        [domain("quad")] [partitioning("fractional_odd")] [outputtopology("triangle_cw")] [outputcontrolpoints(4)] [patchconstantfunc("patch")]
        V hs(InputPatch<V, 4> v, uint i : SV_OutputControlPointID) { V o; o.p = v[i].p * 1.5; return o; }
        [domain("quad")] O ds(F f, float2 u : SV_DomainLocation, const OutputPatch<V, 4> v) {
            O o; o.p = float4(lerp(lerp(v[0].p, v[1].p, u.x), lerp(v[2].p, v[3].p, u.x), u.y), 0.5, 1); o.c = float4(u, f.tint, 1); return o; }
        float4 ps(O o) : SV_Target { return o.c; })";
    auto hull = compile(source, "hs", "hs_5_0"), domain = compile(source, "ds", "ds_5_0");
    if (!hull || !domain) return;
    P<ID3D11HullShader> hs;
    P<ID3D11DomainShader> ds;
    OK(device->CreateHullShader(hull->GetBufferPointer(), hull->GetBufferSize(), nullptr, &hs));
    OK(device->CreateDomainShader(domain->GetBufferPointer(), domain->GetBufferSize(), nullptr, &ds));
    auto t = target();
    clear(t, 0, 0, 0, 1);
    drawInto(t);
    auto vs = vertexShader(source);
    auto ps = pixelShader(source);
    context->VSSetShader(vs, nullptr, 0);
    context->HSSetShader(hs, nullptr, 0);
    context->DSSetShader(ds, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_4_CONTROL_POINT_PATCHLIST);
    context->Draw(4, 0);
    auto p = look(t.texture);
    PIXEL(p, 32, 32, 130, 130, 128, 255, 4);
    PIXEL(p, 9, 9, 8, 8, 128, 255, 6);
    PIXEL(p, 4, 32, 0, 0, 0, 255);
}

TEST(stream_output) {
    const char* source = R"(struct V { float4 p : SV_Position; float2 e : EXTRA; };
        V vs(uint id : SV_VertexID) { V v; v.p = float4(id, id * 2, id * 3, 1); v.e = float2(id + 0.5, 7); return v; }
        float4 again(float4 p : POSITION) : SV_Position { return float4(p.x == 1 ? 3 : -1, p.x == 2 ? -3 : 1, 0.5, 1); }
        float4 ps() : SV_Target { return float4(1, 1, 0, 1); })";
    auto code = compile(source, "vs", "vs_5_0");
    if (!code) return;
    D3D11_SO_DECLARATION_ENTRY entries[] = {{0, "SV_Position", 0, 0, 3, 0}, {0, nullptr, 0, 0, 1, 0}, {0, "EXTRA", 0, 0, 2, 0}};
    UINT stride = 24, zero = 0;
    P<ID3D11GeometryShader> gs;
    OK(device->CreateGeometryShaderWithStreamOutput(code->GetBufferPointer(), code->GetBufferSize(), entries, 3, &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &gs));
    auto vs = vertexShader(source);
    auto out = buffer(nullptr, 24 * 6, D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_VERTEX_BUFFER);
    ID3D11Buffer* b = out;
    D3D11_QUERY_DESC qd = {D3D11_QUERY_SO_STATISTICS, 0};
    P<ID3D11Query> q;
    OK(device->CreateQuery(&qd, &q));
    context->VSSetShader(vs, nullptr, 0);
    context->GSSetShader(gs, nullptr, 0);
    context->SOSetTargets(1, &b, &zero);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    context->Begin(q);
    context->Draw(3, 0);
    // SV_VertexID begins at zero whatever the first vertex is.
    context->Draw(1, 2);
    context->End(q);
    auto v = contents<float>(out);
    CHECK(v[0] == 0 && v[6] == 1 && v[7] == 2 && v[8] == 3 && v[12] == 2 && v[13] == 4 && v[18] == 0 && v[22] == 0.5f);
    CHECK(v[4] == 0.5f && v[5] == 7 && v[10] == 1.5f && v[16] == 2.5f);
    D3D11_QUERY_DATA_SO_STATISTICS s = {};
    while (context->GetData(q, &s, sizeof s, 0) == S_FALSE) Sleep(1);
    CHECK(s.NumPrimitivesWritten == 4 && s.PrimitivesStorageNeeded == 4);
    // Drawn again, as many as were written.
    P<ID3DBlob> pass;
    auto again = vertexShader(source, "again", &pass);
    auto ps = pixelShader(source);
    D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    P<ID3D11InputLayout> layout;
    OK(device->CreateInputLayout(&element, 1, pass->GetBufferPointer(), pass->GetBufferSize(), &layout));
    ID3D11Buffer* none = nullptr;
    context->SOSetTargets(1, &none, &zero);
    context->GSSetShader(nullptr, nullptr, 0);
    auto t = target();
    clear(t, 0, 0, 0, 1);
    drawInto(t);
    context->VSSetShader(again, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetInputLayout(layout);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    setVertices(out, 24);
    context->DrawAuto();
    PIXEL(look(t.texture), 30, 30, 255, 255, 0, 255);
}

TEST(queries) {
    auto t = target();
    clear(t, 0, 0, 0, 1);
    drawInto(t);
    setFull("ps");
    P<ID3D11Query> seen, event, time[2], clock, counts;
    P<ID3D11Predicate> any;
    D3D11_QUERY_DESC d = {D3D11_QUERY_OCCLUSION, 0};
    OK(device->CreateQuery(&d, &seen));
    d.Query = D3D11_QUERY_EVENT;
    OK(device->CreateQuery(&d, &event));
    d.Query = D3D11_QUERY_TIMESTAMP;
    OK(device->CreateQuery(&d, &time[0]));
    OK(device->CreateQuery(&d, &time[1]));
    d.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
    OK(device->CreateQuery(&d, &clock));
    d.Query = D3D11_QUERY_PIPELINE_STATISTICS;
    OK(device->CreateQuery(&d, &counts));
    d.Query = D3D11_QUERY_OCCLUSION_PREDICATE;
    OK(device->CreatePredicate(&d, &any));
    auto other = target();
    context->Begin(clock);
    context->End(time[0]);
    context->Begin(seen);
    context->Begin(counts);
    context->Begin(any);
    context->Draw(3, 0);
    // The query goes on over a change of target.
    drawInto(other);
    context->Draw(3, 0);
    context->End(any);
    context->End(counts);
    context->End(seen);
    context->End(time[1]);
    context->End(clock);
    context->End(event);
    auto wait = [&](ID3D11Asynchronous* q, void* data, UINT size) {
        for (int i = 0; i < 5000; i++) {
            HRESULT hr = context->GetData(q, data, size, 0);
            if (hr == S_OK) return true;
            if (FAILED(hr)) break;
            Sleep(1);
        }
        FAIL("no answer");
        return false;
    };
    UINT64 number = 0, a = 0, b = 0;
    BOOL yes = FALSE;
    CHECK(wait(event, &yes, sizeof yes) && yes);
    CHECK(wait(seen, &number, sizeof number) && number == 64 * 64 * 2);
    yes = FALSE;
    CHECK(wait(any, &yes, sizeof yes) && yes);
    CHECK(wait(time[0], &a, 8) && wait(time[1], &b, 8) && b >= a);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT c = {};
    CHECK(wait(clock, &c, sizeof c) && c.Frequency > 1000 && !c.Disjoint);
    D3D11_QUERY_DATA_PIPELINE_STATISTICS s = {};
    CHECK(wait(counts, &s, sizeof s) && s.IAVertices == 6 && s.PSInvocations >= 64 * 64 * 2);
    // DXVK, which the tests are held against, leaves nothing out for a predicate.
    if (getenv("GAMEDECK_TEST_NO_PREDICATION")) return;
    // What a predicate says to leave out is left out: it saw pixels, so what is bound to TRUE does nothing.
    const float black[4] = {0, 0, 0, 1}, red[4] = {1, 0, 0, 1};
    context->ClearRenderTargetView(t.view, black);
    context->SetPredication(any, TRUE);
    context->ClearRenderTargetView(t.view, red);
    context->SetPredication(nullptr, FALSE);
    PIXEL(look(t.texture), 30, 30, 0, 0, 0, 255);
    context->SetPredication(any, FALSE);
    context->ClearRenderTargetView(t.view, red);
    context->SetPredication(nullptr, FALSE);
    PIXEL(look(t.texture), 30, 30, 255, 0, 0, 255);
}

TEST(lists) {
    P<ID3D11DeviceContext> other;
    OK(device->CreateDeferredContext(0, &other));
    auto t = target();
    clear(t, 0, 0, 0, 1);
    drawInto(t);
    setBasic();
    auto c = buffer(nullptr, 32, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC);
    auto v = buffer(quad(-1, 1, 0, -1, 0.5f, 1, 0, 1, 1), D3D11_BIND_VERTEX_BUFFER);
    auto vs = vertexShader(BASIC, "full");
    auto ps = pixelShader(BASIC, "constant");
    ID3D11RenderTargetView* view = t.view;
    D3D11_VIEWPORT half = {32, 0, 32, 64, 0, 1};
    other->OMSetRenderTargets(1, &view, nullptr);
    other->RSSetViewports(1, &half);
    other->VSSetShader(vs, nullptr, 0);
    other->PSSetShader(ps, nullptr, 0);
    other->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_MAPPED_SUBRESOURCE m;
    OK(other->Map(c, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
    float green[8] = {0, 1, 0, 1};
    memcpy(m.pData, green, sizeof green);
    other->Unmap(c, 0);
    ID3D11Buffer* b = c;
    other->PSSetConstantBuffers(0, 1, &b);
    other->Draw(3, 0);
    P<ID3D11CommandList> list;
    OK(other->FinishCommandList(FALSE, &list));
    // What is set here stays as it was after the list.
    auto zero = buffer(std::vector<float>(8), D3D11_BIND_CONSTANT_BUFFER);
    setConstants(zero);
    setVertices(v);
    context->ExecuteCommandList(list, TRUE);
    context->Draw(6, 0);
    auto p = look(t.texture);
    PIXEL(p, 10, 10, 255, 0, 255, 255);
    PIXEL(p, 50, 10, 0, 255, 0, 255);
    context->ExecuteCommandList(list, FALSE);
    P<ID3D11VertexShader> left;
    context->VSGetShader(&left, nullptr, nullptr);
    CHECK(!left);
}

TEST(small_things) {
    // Mips made by the chip.
    D3D11_TEXTURE2D_DESC d = {8, 8, 0, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0,
                              D3D11_RESOURCE_MISC_GENERATE_MIPS};
    P<ID3D11Texture2D> t;
    P<ID3D11ShaderResourceView> view;
    OK(device->CreateTexture2D(&d, nullptr, &t));
    t->GetDesc(&d);
    CHECK(d.MipLevels == 4);
    std::vector<uint32_t> half(64);
    for (int i = 0; i < 64; i++) half[i] = i % 8 < 4 ? 0xFFFFFFFF : 0xFF000000;
    context->UpdateSubresource(t, 0, nullptr, half.data(), 32, 0);
    OK(device->CreateShaderResourceView(t, nullptr, &view));
    context->GenerateMips(view);
    PIXEL(look(t, 2), 0, 0, 255, 255, 255, 255);
    PIXEL(look(t, 2), 1, 1, 0, 0, 0, 255);
    PIXEL(look(t, 3), 0, 0, 128, 128, 128, 255);
    // A part of a target cleared.
    P<ID3D11DeviceContext1> one;
    OK(context->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&one)));
    auto a = target();
    clear(a, 1, 0, 0, 1);
    float blue[] = {0, 0, 1, 1};
    D3D11_RECT r = {10, 10, 20, 20};
    one->ClearView(a.view, blue, &r, 1);
    auto p = look(a.texture);
    PIXEL(p, 15, 15, 0, 0, 255, 255);
    PIXEL(p, 25, 15, 255, 0, 0, 255);
    // A part of one copied into another, and within itself.
    auto b = target();
    clear(b, 0, 1, 0, 1);
    D3D11_BOX box = {12, 12, 0, 18, 18, 1};
    context->CopySubresourceRegion(b.texture, 0, 40, 40, 0, a.texture, 0, &box);
    context->CopySubresourceRegion(b.texture, 0, 0, 0, 0, b.texture, 0, &box);
    p = look(b.texture);
    PIXEL(p, 42, 42, 0, 0, 255, 255);
    PIXEL(p, 47, 47, 0, 255, 0, 255);
    // Scissors.
    D3D11_RASTERIZER_DESC rd = {D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, TRUE, FALSE, FALSE};
    P<ID3D11RasterizerState> state;
    OK(device->CreateRasterizerState(&rd, &state));
    clear(a, 0, 0, 0, 1);
    drawInto(a);
    setFull("ps");
    context->RSSetState(state);
    context->RSSetScissorRects(1, &r);
    context->Draw(3, 0);
    p = look(a.texture);
    PIXEL(p, 15, 15, 255, 255, 255, 255);
    PIXEL(p, 5, 5, 0, 0, 0, 255);
}
