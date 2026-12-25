// What a program drew with is ready before it draws the next time. The workflow runs these alone and
// twice, with a folder for shaders, and reads in the log how many pipelines were ready.
#include "nine.h"

// Time for other threads to make what is expected; without a folder nothing is.
static void makeReady(DWORD ms) {
    if (getenv("GAMEDECK_SHADER_CACHE")) Sleep(ms);
}

TEST(again_the_same) {
    const char* source = R"(
        struct V { float4 p : SV_Position; float4 c : COLOR; };
        V vs(float2 p : POSITION, float4 c : COLOR) { V v; v.p = float4(p, 0.5, 1); v.c = c; return v; }
        [maxvertexcount(3)] void gs(triangle V i[3], inout TriangleStream<V> s) { for (uint n = 0; n < 3; n++) { V v = i[n]; v.c.b = 1; s.Append(v); } }
        float4 ps(V v) : SV_Target { return v.c; }
        struct O { float4 a : SV_Target0; float4 b : SV_Target1; };
        O two(V v) { O o; o.a = v.c; o.b = float4(0.5, 0.5, 0.5, 0.5); return o; })";
    P<ID3DBlob> code;
    auto vs = vertexShader(source, "vs", &code);
    auto ps = pixelShader(source), two = pixelShader(source, "two");
    auto geometry = compile(source, "gs", "gs_5_0");
    if (!vs || !ps || !two || !geometry) return;
    P<ID3D11GeometryShader> gs;
    OK(device->CreateGeometryShader(geometry->GetBufferPointer(), geometry->GetBufferSize(), nullptr, &gs));
    makeReady(2000);

    const D3D11_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    P<ID3D11InputLayout> layout;
    OK(device->CreateInputLayout(elements, 2, code->GetBufferPointer(), code->GetBufferSize(), &layout));
    struct Corner {
        float x, y;
        uint32_t color;
    };
    auto v = buffer(std::vector<Corner>{{-1, 1, 0x80002080}, {3, 1, 0x80002080}, {-1, -3, 0x80002080}}, D3D11_BIND_VERTEX_BUFFER);
    ID3D11Buffer* corners = v;
    UINT stride = sizeof(Corner), offset = 0;
    context->IASetVertexBuffers(0, 1, &corners, &stride, &offset);
    context->IASetInputLayout(layout);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs, nullptr, 0);
    auto t = target();
    drawInto(t);
    clear(t, 0, 0, 0, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->Draw(3, 0);
    PIXEL(look(t.texture), 20, 20, 128, 32, 0, 128);
    // With transparency, of either kind, and with one more shader.
    D3D11_BLEND_DESC d = {};
    d.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15};
    P<ID3D11BlendState> state;
    OK(device->CreateBlendState(&d, &state));
    context->OMSetBlendState(state, nullptr, ~0u);
    context->Draw(3, 0);
    PIXEL(look(t.texture), 20, 20, 255, 64, 0, 255);
    context->GSSetShader(gs, nullptr, 0);
    context->Draw(3, 0);
    PIXEL(look(t.texture), 20, 20, 255, 96, 255, 255);
    context->GSSetShader(nullptr, nullptr, 0);
    d.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC1_COLOR, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 15};
    OK(device->CreateBlendState(&d, &state));
    context->OMSetBlendState(state, nullptr, ~0u);
    context->PSSetShader(two, nullptr, 0);
    context->Draw(3, 0);
    PIXEL(look(t.texture), 20, 20, 64, 16, 0, 128);
}

TEST(again_nine) {
    IDirect3DDevice9* d = nine();
    if (!d) return;
    auto vs = vertex9(d, "struct V { float4 p : POSITION; float2 t : TEXCOORD0; }; V vs(float4 p : POSITION, float2 t : TEXCOORD0) { V v; v.p = p; v.t = t; return v; }", "vs_2_0");
    auto ps = pixel9(d, "float4 ps(float2 t : TEXCOORD0) : COLOR { return float4(0.5, 0.25, 1, t.x); }", "ps_2_0");
    if (!vs || !ps) return;
    makeReady(2000);
    rectangle(d, 0, 0, 64, 32, 0xFF8040C0);
    OK(d->SetVertexShader(vs));
    OK(d->SetPixelShader(ps));
    // What nobody can tell from the shaders: the left half does not pass.
    OK(d->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE));
    OK(d->SetRenderState(D3DRS_ALPHAREF, 0x80));
    OK(d->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER));
    cover(d);
    Seen s = seen(d);
    SEE(s, 10, 10, 0xFF8040C0);
    SEE_NEAR(s, 50, 10, 0xC98040FF, 3);
    SEE(s, 10, 50, 0xFF000000);
    // The device stays, and says how it went when it has been quiet for a while.
    makeReady(5000);
}
