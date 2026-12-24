// Direct3D 10, by way of Windows' own d3d10_1.dll.
#include "check.h"

#include <d3d10_1.h>

#define PIXEL_AT(m, x, y, want)                                                                                                             \
    do {                                                                                                                                    \
        uint32_t is = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>((m).pData) + (y) * (m).RowPitch)[x];                                \
        for (int part = 0; part < 32; part += 8)                                                                                            \
            if (std::abs(int(is >> part & 255) - int((want) >> part & 255)) > 2) {                                                          \
                FAIL("at %d,%d there is %08x, not %08x", x, y, is, want);                                                                   \
                break;                                                                                                                      \
            }                                                                                                                               \
    } while (0)

TEST(direct3d_10) {
    auto create = reinterpret_cast<decltype(&D3D10CreateDevice1)>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryA("d3d10_1.dll"), "D3D10CreateDevice1")));
    if (!create) return FAIL("no d3d10_1.dll");
    P<ID3D10Device1> d;
    OK(create(nullptr, D3D10_DRIVER_TYPE_HARDWARE, nullptr, 0, D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, &d));
    CHECK(d->GetFeatureLevel() == D3D10_FEATURE_LEVEL_10_1);
    const char* source = R"(
        cbuffer C : register(b0) { float4 tint; }; Texture2D t : register(t0); SamplerState s : register(s0);
        struct V { float4 p : SV_Position; float2 t : TEXCOORD; };
        V vs(float2 p : POSITION, float2 t : TEXCOORD) { V v; v.p = float4(p, 0.5, 1); v.t = t; return v; }
        float4 ps(V v) : SV_Target { return t.Sample(s, v.t) * tint; })";
    auto vsCode = compile(source, "vs", "vs_4_0"), psCode = compile(source, "ps", "ps_4_0");
    if (!vsCode || !psCode) return;
    P<ID3D10VertexShader> vs;
    P<ID3D10PixelShader> ps;
    P<ID3D10InputLayout> layout;
    OK(d->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), &vs));
    OK(d->CreatePixelShader(psCode->GetBufferPointer(), psCode->GetBufferSize(), &ps));
    D3D10_INPUT_ELEMENT_DESC elements[] = {{"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D10_INPUT_PER_VERTEX_DATA, 0},
                                           {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D10_INPUT_PER_VERTEX_DATA, 0}};
    OK(d->CreateInputLayout(elements, 2, vsCode->GetBufferPointer(), vsCode->GetBufferSize(), &layout));

    float corners[] = {-1, 1, 0, 0, 1, 1, 1, 0, -1, -1, 0, 1, 1, -1, 1, 1};
    D3D10_BUFFER_DESC bd = {sizeof corners, D3D10_USAGE_IMMUTABLE, D3D10_BIND_VERTEX_BUFFER, 0, 0};
    D3D10_SUBRESOURCE_DATA from = {corners, 0, 0};
    P<ID3D10Buffer> vertices, constants;
    OK(d->CreateBuffer(&bd, &from, &vertices));
    bd = {16, D3D10_USAGE_DYNAMIC, D3D10_BIND_CONSTANT_BUFFER, D3D10_CPU_ACCESS_WRITE, 0};
    OK(d->CreateBuffer(&bd, nullptr, &constants));
    float* tint = nullptr;
    OK(constants->Map(D3D10_MAP_WRITE_DISCARD, 0, reinterpret_cast<void**>(&tint)));
    tint[0] = tint[1] = tint[3] = 1;
    tint[2] = 0.5f;
    constants->Unmap();

    uint32_t texels[] = {0xFF0000FF, 0xFF00FF00, 0xFFFF0000, 0xFFFFFFFF};
    D3D10_TEXTURE2D_DESC td = {2, 2, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D10_USAGE_DEFAULT, D3D10_BIND_SHADER_RESOURCE, 0, 0};
    from = {texels, 8, 0};
    P<ID3D10Texture2D> texture, target, staging;
    P<ID3D10ShaderResourceView> read;
    P<ID3D10RenderTargetView> view;
    OK(d->CreateTexture2D(&td, &from, &texture));
    OK(d->CreateShaderResourceView(texture, nullptr, &read));
    td.Width = td.Height = 16;
    td.BindFlags = D3D10_BIND_RENDER_TARGET;
    OK(d->CreateTexture2D(&td, nullptr, &target));
    OK(d->CreateRenderTargetView(target, nullptr, &view));
    td.Usage = D3D10_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
    OK(d->CreateTexture2D(&td, nullptr, &staging));
    D3D10_SAMPLER_DESC sd = {D3D10_FILTER_MIN_MAG_MIP_POINT, D3D10_TEXTURE_ADDRESS_CLAMP, D3D10_TEXTURE_ADDRESS_CLAMP, D3D10_TEXTURE_ADDRESS_CLAMP, 0, 1,
                             D3D10_COMPARISON_NEVER, {}, 0, D3D10_FLOAT32_MAX};
    P<ID3D10SamplerState> sampler;
    OK(d->CreateSamplerState(&sd, &sampler));
    D3D10_BLEND_DESC blend = {FALSE, {TRUE}, D3D10_BLEND_ONE, D3D10_BLEND_ONE, D3D10_BLEND_OP_ADD, D3D10_BLEND_ONE, D3D10_BLEND_ZERO, D3D10_BLEND_OP_ADD, {15}};
    P<ID3D10BlendState> adding;
    OK(d->CreateBlendState(&blend, &adding));
    D3D10_QUERY_DESC qd = {D3D10_QUERY_PIPELINE_STATISTICS, 0};
    P<ID3D10Query> query;
    OK(d->CreateQuery(&qd, &query));

    ID3D10Buffer *vb = vertices, *cb = constants;
    ID3D10ShaderResourceView* srv = read;
    ID3D10SamplerState* sp = sampler;
    ID3D10RenderTargetView* rtv = view;
    UINT stride = 16, offset = 0;
    D3D10_VIEWPORT viewport = {0, 0, 16, 16, 0, 1};
    float dark[] = {0, 0.25f, 0, 1};
    d->ClearRenderTargetView(view, dark);
    d->IASetInputLayout(layout);
    d->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    d->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    d->VSSetShader(vs);
    d->PSSetShader(ps);
    d->PSSetConstantBuffers(0, 1, &cb);
    d->PSSetShaderResources(0, 1, &srv);
    d->PSSetSamplers(0, 1, &sp);
    d->OMSetRenderTargets(1, &rtv, nullptr);
    d->OMSetBlendState(adding, dark, ~0u);
    d->RSSetViewports(1, &viewport);
    query->Begin();
    d->Draw(4, 0);
    query->End();
    d->CopyResource(staging, target);
    D3D10_MAPPED_TEXTURE2D m;
    OK(staging->Map(0, D3D10_MAP_READ, 0, &m));
    PIXEL_AT(m, 2, 2, 0xFF0040FF);
    PIXEL_AT(m, 12, 2, 0xFF00FF00);
    PIXEL_AT(m, 2, 12, 0xFF804000);
    PIXEL_AT(m, 12, 12, 0xFF80FFFF);
    staging->Unmap(0);
    // DXVK gives the longer list of Direct3D 11, which has these first.
    UINT64 counts[16] = {};
    CHECK(query->GetDataSize() <= sizeof counts);
    HRESULT hr = S_FALSE;
    for (int i = 0; i < 2000 && hr == S_FALSE; i++) {
        hr = query->GetData(counts, query->GetDataSize(), 0);
        Sleep(1);
    }
    D3D10_QUERY_DATA_PIPELINE_STATISTICS counted;
    memcpy(&counted, counts, sizeof counted);
    if (hr != S_OK || counted.IAVertices != 4 || counted.PSInvocations < 256)
        FAIL("counted %08lx %u %u", static_cast<unsigned long>(hr), UINT(counted.IAVertices), UINT(counted.PSInvocations));

    // What was set is the very same object when asked for.
    P<ID3D10Buffer> now;
    P<ID3D10RenderTargetView> into;
    P<ID3D10BlendState> state;
    UINT mask = 0;
    float factor[4];
    d->PSGetConstantBuffers(0, 1, &now);
    d->OMGetRenderTargets(1, &into, nullptr);
    d->OMGetBlendState(&state, factor, &mask);
    CHECK(now == constants && into == view && state == adding && factor[1] == 0.25f);
    P<ID3D10Resource> of;
    into->GetResource(&of);
    P<IUnknown> one, other;
    of->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&one));
    target->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&other));
    CHECK(one == other);
    target->GetDesc(&td);
    CHECK(td.Width == 16 && td.BindFlags == D3D10_BIND_RENDER_TARGET);
    blend = {};
    state->GetDesc(&blend);
    CHECK(blend.BlendEnable[0] && !blend.BlendEnable[1] && blend.DestBlend == D3D10_BLEND_ONE);
}

TEST(large_texture) {
    // Each mip has a colour of its own. A phone with little memory may leave the largest out, and then
    // the next one is seen in its place.
    bool skipped = GetEnvironmentVariableA("GAMEDECK_TEXTURE_SKIP", nullptr, 0) != 0;
    std::vector<uint32_t> texels[3];
    D3D11_SUBRESOURCE_DATA from[3];
    uint32_t colors[] = {0xFF0000FF, 0xFF00FF00, 0xFFFF0000};
    for (UINT i = 0; i < 3; i++) {
        texels[i].assign((1024u >> i) * (1024u >> i), colors[i]);
        from[i] = {texels[i].data(), (1024u >> i) * 4, 0};
    }
    D3D11_TEXTURE2D_DESC d = {1024, 1024, 3, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    P<ID3D11Texture2D> texture;
    OK(device->CreateTexture2D(&d, from, &texture));
    texture->GetDesc(&d);
    CHECK(d.Width == 1024 && d.MipLevels == 3);
    auto cs = computeShader("Texture2D<float4> t : register(t0); SamplerState s : register(s0); RWStructuredBuffer<float4> o : register(u0);"
                            "[numthreads(1, 1, 1)] void cs() { o[0] = t.SampleLevel(s, float2(0.5, 0.5), 0); }");
    auto out = buffer(nullptr, 16, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
    P<ID3D11UnorderedAccessView> uav;
    OK(device->CreateUnorderedAccessView(out, nullptr, &uav));
    ID3D11UnorderedAccessView* u = uav;
    context->CSSetShader(cs, nullptr, 0);
    context->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
    for (UINT mip = 0; mip < 3; mip++) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = d.Format;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D = {mip, 1};
        P<ID3D11ShaderResourceView> view;
        OK(device->CreateShaderResourceView(texture, &sd, &view));
        ID3D11ShaderResourceView* v = view;
        context->CSSetShaderResources(0, 1, &v);
        context->Dispatch(1, 1, 1);
        auto got = contents<float>(out);
        UINT seen = skipped ? std::max(mip, 1u) : mip;
        CHECK(got[0] == (seen == 0) && got[1] == (seen == 1) && got[2] == (seen == 2));
    }
    // Written anew, whole and in part.
    texels[1].assign(512 * 512, 0xFFFFFFFF);
    context->UpdateSubresource(texture, 0, nullptr, texels[0].data(), 4096, 0);
    context->UpdateSubresource(texture, 1, nullptr, texels[1].data(), 2048, 0);
    PIXEL(look(texture, 1), 100, 100, 255, 255, 255, 255);
    PIXEL(look(texture, 2), 100, 100, 0, 0, 255, 255);
}
