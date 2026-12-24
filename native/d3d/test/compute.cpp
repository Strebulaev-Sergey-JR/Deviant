// Shaders that compute: every kind of arithmetic against what the processor gets, and every kind of buffer.
#include "check.h"

static P<ID3D11UnorderedAccessView> uavOf(ID3D11Resource* r, const D3D11_UNORDERED_ACCESS_VIEW_DESC* d = nullptr) {
    P<ID3D11UnorderedAccessView> v;
    if (FAILED(device->CreateUnorderedAccessView(r, d, &v))) FAIL("no view to write by");
    return v;
}
static P<ID3D11ShaderResourceView> srvOf(ID3D11Resource* r, const D3D11_SHADER_RESOURCE_VIEW_DESC* d = nullptr) {
    P<ID3D11ShaderResourceView> v;
    if (FAILED(device->CreateShaderResourceView(r, d, &v))) FAIL("no view to read by");
    return v;
}
static void setUav(UINT slot, ID3D11UnorderedAccessView* v, UINT count = ~0u) { context->CSSetUnorderedAccessViews(slot, 1, &v, &count); }
static void setSrv(UINT slot, ID3D11ShaderResourceView* v) { context->CSSetShaderResources(slot, 1, &v); }
static P<ID3D11Buffer> words(UINT count, const void* data = nullptr) {
    return buffer(data, count * 4, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4);
}

static uint32_t bits(float f) {
    uint32_t v;
    memcpy(&v, &f, 4);
    return v;
}

// Runs lines of a shader that write uints to o, with a and b to compute from.
static std::vector<uint32_t> run(const char* body, UINT count, const std::vector<uint32_t>& in) {
    std::string source = "StructuredBuffer<uint> in_ : register(t0); RWStructuredBuffer<uint> o : register(u0);\n"
                         "uint u(uint i) { return in_[i]; } int s(uint i) { return asint(in_[i]); } float f(uint i) { return asfloat(in_[i]); }\n"
                         "[numthreads(1, 1, 1)] void cs() {\n";
    source += body;
    source += "}";
    auto cs = computeShader(source.c_str());
    auto from = words(UINT(in.size()), in.data()), to = words(count);
    auto view = srvOf(from);
    auto out = uavOf(to);
    context->CSSetShader(cs, nullptr, 0);
    setSrv(0, view);
    setUav(0, out);
    context->Dispatch(1, 1, 1);
    return contents<uint32_t>(to);
}

struct Want {
    const char* what;
    uint32_t value;
};
static void compare(const std::vector<uint32_t>& got, const std::vector<Want>& want) {
    for (size_t i = 0; i < want.size(); i++)
        if (got[i] != want[i].value) FAIL("%s is %08x, not %08x", want[i].what, got[i], want[i].value);
}
static void compareNear(const std::vector<uint32_t>& got, const std::vector<std::pair<const char*, float>>& want) {
    for (size_t i = 0; i < want.size(); i++) {
        float v;
        memcpy(&v, &got[i], 4);
        if (!(std::abs(v - want[i].second) <= 1e-4f * std::max(1.f, std::abs(want[i].second)))) FAIL("%s is %g, not %g", want[i].first, v, want[i].second);
    }
}

TEST(whole_numbers) {
    std::vector<Want> want;
    std::string body;
    auto add = [&](const char* what, uint32_t value) {
        body += "o[" + std::to_string(want.size()) + "] = " + what + ";\n";
        want.push_back({what, value});
    };
    std::vector<uint32_t> in = {7, uint32_t(-3), 0xF0F01234, 5, 40, 0x80000000, 0};
    add("u(0) + u(3)", 12);
    add("s(1) * s(0)", uint32_t(-21));
    add("s(1) / 2", uint32_t(-1));
    add("s(1) % 2", uint32_t(-1));
    add("u(2) / u(0)", 0xF0F01234 / 7);
    add("u(2) % u(0)", 0xF0F01234 % 7);
    add("u(0) / u(6)", 0xFFFFFFFF);
    add("u(0) << u(3)", 7 << 5);
    add("u(0) << u(4)", 7 << 8);  // only five bits count
    add("s(1) >> 1", uint32_t(-2));
    add("u(1) >> 1", 0x7FFFFFFE);
    add("~u(0)", ~7u);
    add("u(2) ^ u(0)", 0xF0F01234 ^ 7);
    add("min(s(0), s(1))", uint32_t(-3));
    add("max(u(0), u(1))", uint32_t(-3));
    add("abs(s(1))", 3);
    add("countbits(u(2))", 13);
    add("firstbithigh(u(0))", 2);
    add("firstbitlow(u(4))", 3);
    add("firstbithigh(s(1))", 1);
    add("reversebits(u(0))", 0xE0000000);
    add("firstbithigh(u(6))", 0xFFFFFFFF);
    add("(u(2) >> 4) & 0xFF", 0x23);
    add("(s(2) << 20) >> 24", 0x23);
    add("s(1) < s(0) ? 11 : 22", 11);
    add("u(1) < u(0) ? 11 : 22", 22);
    add("(uint)f(6)", 0);
    add("asuint((float)s(1))", bits(-3));
    add("asuint((float)u(5))", bits(2147483648.f));
    add("f32tof16(1.5)", 0x3E00);
    add("asuint(f16tof32(0xC500))", bits(-5));
    add("(u(0) == 7 && s(1) != 7) ? 1 : 0", 1);
    compare(run(body.c_str(), UINT(want.size()), in), want);
}

TEST(fractions) {
    std::vector<std::pair<const char*, float>> want;
    std::string body;
    auto add = [&](const char* what, float value) {
        body += "o[" + std::to_string(want.size()) + "] = asuint((float)(" + what + "));\n";
        want.push_back({what, value});
    };
    std::vector<uint32_t> in = {bits(2.5f), bits(-1.25f), bits(0), bits(3), bits(0.3f), bits(INFINITY), bits(NAN), bits(-7.5f)};
    add("f(0) + f(1) * f(3)", -1.25f);
    add("f(0) / f(1)", -2);
    add("floor(f(1))", -2);
    add("ceil(f(1))", -1);
    add("trunc(f(1))", -1);
    add("round(f(0))", 2);
    add("round(f(7))", -8);
    add("frac(f(1))", 0.75f);
    add("sqrt(f(0))", std::sqrt(2.5f));
    add("rsqrt(f(3))", 1 / std::sqrt(3.f));
    add("rcp(f(3))", 1 / 3.f);
    add("exp2(f(0))", std::exp2(2.5f));
    add("log2(f(3))", std::log2(3.f));
    add("pow(f(0), f(3))", 15.625f);
    add("sin(f(4))", std::sin(0.3f));
    add("cos(f(4))", std::cos(0.3f));
    add("atan2(f(0), f(1))", std::atan2(2.5f, -1.25f));
    add("saturate(f(0))", 1);
    add("saturate(f(1))", 0);
    add("saturate(f(6))", 0);
    add("min(f(6), f(3))", 3);
    add("max(f(3), f(6))", 3);
    add("clamp(f(1), f(2), f(3))", 0);
    add("lerp(f(0), f(3), 0.5)", 2.75f);
    add("dot(float3(f(0), f(1), f(3)), float3(1, 2, 3))", 9);
    add("length(float2(f(3), 4))", 5);
    add("fmod(f(7), f(3))", -1.5f);
    add("(int)f(1)", -1);
    add("(uint)f(3)", 3);
    add("f(6) == f(6) ? 1 : 2", 2);
    add("f(6) != f(6) ? 1 : 2", 1);
    add("isnan(f(6)) ? 1 : 2", 1);
    add("isinf(f(5)) ? 1 : 2", 1);
    add("f(1) < f(2) ? f(0) : f(3)", 2.5f);
    add("sign(f(1))", -1);
    add("step(f(0), f(3))", 1);
    add("smoothstep(0, 1, 0.25)", 0.15625f);
    add("mad(f(0), f(3), f(1))", 6.25f);
    compareNear(run(body.c_str(), UINT(want.size()), in), want);
}

TEST(control_flow) {
    auto got = run(R"(
        uint sum = 0;
        for (uint i = 0; i < 20; i++) { if (i == 3) continue; if (i > u(0)) break; sum += i; }
        o[0] = sum;
        uint n = 0; [loop] while (true) { n++; if (n * n > u(1)) break; } o[1] = n;
        for (uint k = 0; k < 4; k++) { uint r; switch (k) { case 0: r = 10; break; case 1: case 2: r = 20 + k; break; default: r = 30; break; } o[2 + k] = r; }
        uint table[5] = {3, 1, 4, 1, 5}; for (uint j = 0; j < 5; j++) table[j] += u(j % 2); uint t = 0; for (uint m = 0; m < 5; m++) t = t * 100 + table[(m + u(2)) % 5] % 100; o[6] = t;
        static const uint fixed[4] = {100, 200, 300, 400}; o[7] = fixed[u(2)];
        o[8] = 1; if (u(0) == 10) { o[8] = 2; if (u(1) == 0) return; o[8] = 3; return; } o[8] = 4;
    )", 9, {10, 50, 1});
    compare(got, {{"a loop with breaks", 52}, {"a loop without end", 8}, {"case 0", 10}, {"case 1", 21}, {"case 2", 22}, {"the default", 30},
                  {"an array", ((((51 * 100u + 14) * 100 + 51) * 100 + 15) * 100 + 13)}, {"a table", 200}, {"an early return", 3}});
}

TEST(buffers) {
    const char* source = R"(
        struct S { float a; uint2 b; };
        StructuredBuffer<S> structured : register(t0); ByteAddressBuffer raw : register(t1); Buffer<float4> typed : register(t2);
        RWStructuredBuffer<S> outS : register(u0); RWByteAddressBuffer outR : register(u1); RWBuffer<float> outT : register(u2); RWTexture2D<float4> image : register(u3);
        RWTexture2D<uint> counts : register(u4);
        [numthreads(4, 1, 1)] void cs(uint3 id : SV_DispatchThreadID) {
            S s = structured[id.x]; s.a += 1; s.b = s.b.yx; outS[id.x + 1] = s;
            outR.Store2(id.x * 8, raw.Load2(id.x * 8 + 4)); outR.InterlockedAdd(64, id.x + 1);
            outT[id.x] = typed[id.x].z * 255; image[uint2(id.x, 1)] = float4(id.x / 4.0, 1, 0, 1); InterlockedMax(counts[uint2(0, 0)], id.x * 3);
        })";
    struct S {
        float a;
        uint32_t b[2];
    };
    std::vector<S> s;
    std::vector<uint32_t> r, t;
    for (uint32_t i = 0; i < 8; i++) s.push_back({float(i), {i * 10, i * 20}}), t.push_back(i << 16);
    for (uint32_t i = 0; i < 32; i++) r.push_back(i + 1000);
    auto cs = computeShader(source);
    auto inS = buffer(s, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED);
    auto inR = buffer(r, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
    auto inT = buffer(t, D3D11_BIND_SHADER_RESOURCE);
    auto outS = buffer(nullptr, 12 * 8, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 12);
    auto outR = buffer(nullptr, 128, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
    auto outT = buffer(nullptr, 16, D3D11_BIND_UNORDERED_ACCESS);
    // Views that begin somewhere inside.
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    sd.Buffer.FirstElement = 1;
    sd.Buffer.NumElements = 7;
    auto vS = srvOf(inS, &sd);
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    auto vT = srvOf(inT, &sd);
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    sd.Format = DXGI_FORMAT_R32_TYPELESS;
    sd.BufferEx = {4, 28, D3D11_BUFFEREX_SRV_FLAG_RAW};
    auto vR = srvOf(inR, &sd);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Format = DXGI_FORMAT_R32_TYPELESS;
    ud.Buffer = {0, 32, D3D11_BUFFER_UAV_FLAG_RAW};
    auto uR = uavOf(outR, &ud);
    ud.Format = DXGI_FORMAT_R32_FLOAT;
    ud.Buffer = {0, 4, 0};
    auto uT = uavOf(outT, &ud);
    D3D11_TEXTURE2D_DESC td = {4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    P<ID3D11Texture2D> image, counts;
    OK(device->CreateTexture2D(&td, nullptr, &image));
    td.Format = DXGI_FORMAT_R32_UINT;
    OK(device->CreateTexture2D(&td, nullptr, &counts));
    auto uS = uavOf(outS);
    auto uI = uavOf(image);
    auto uC = uavOf(counts);
    context->CSSetShader(cs, nullptr, 0);
    setSrv(0, vS);
    setSrv(1, vR);
    setSrv(2, vT);
    setUav(0, uS);
    setUav(1, uR);
    setUav(2, uT);
    setUav(3, uI);
    setUav(4, uC);
    context->Dispatch(1, 1, 1);
    auto gotS = contents<S>(outS);
    auto gotR = contents<uint32_t>(outR);
    auto gotT = contents<float>(outT);
    CHECK(gotS[0].a == 0 && gotS[1].a == 2 && gotS[1].b[0] == 20 && gotS[1].b[1] == 10 && gotS[4].a == 5 && gotS[4].b[0] == 80);
    CHECK(gotR[0] == 1005 && gotR[1] == 1006 && gotR[6] == 1011 && gotR[16] == 10);
    CHECK(std::abs(gotT[0] - 1) < 0.01f && std::abs(gotT[3] - 4) < 0.01f);
    auto p = look(image);
    PIXEL(p, 2, 1, 128, 255, 0, 255);
    PIXEL(p, 2, 2, 0, 0, 0, 0);
    CHECK(look(counts).at<uint32_t>(0, 0) == 9);
}

TEST(lists_of_unknown_length) {
    const char* source = R"(
        AppendStructuredBuffer<uint> more : register(u0); ConsumeStructuredBuffer<uint> less : register(u1); RWStructuredBuffer<uint> counted : register(u2);
        [numthreads(8, 1, 1)] void cs(uint3 id : SV_DispatchThreadID) { if (id.x & 1) more.Append(id.x); if (id.x < 3) counted[less.Consume()] = 1; }
        [numthreads(8, 1, 1)] void ticks(uint3 id : SV_DispatchThreadID) { counted.IncrementCounter(); })";
    auto cs = computeShader(source), ticks = computeShader(source, "ticks");
    auto more = words(16), counted = words(8), arguments = buffer(nullptr, 32, 0, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    uint32_t numbers[] = {4, 3, 2, 1, 0, 7, 6, 5};
    auto less = words(8, numbers);
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer = {0, 16, D3D11_BUFFER_UAV_FLAG_APPEND};
    auto uMore = uavOf(more, &ud);
    ud.Buffer.NumElements = 8;
    auto uLess = uavOf(less, &ud);
    ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_COUNTER;
    auto uCounted = uavOf(counted, &ud);
    context->CSSetShader(cs, nullptr, 0);
    setUav(0, uMore, 2);
    setUav(1, uLess, 5);
    setUav(2, uCounted, 0);
    context->Dispatch(1, 1, 1);
    auto got = contents<uint32_t>(more);
    CHECK(got[0] == 0 && got[1] == 0 && got[2] + got[3] + got[4] + got[5] == 1 + 3 + 5 + 7 && got[6] == 0);
    // Slots 4, 3 and 2 held 0, 1 and 2.
    got = contents<uint32_t>(counted);
    CHECK(got[0] == 1 && got[1] == 1 && got[2] == 1 && got[3] == 0);
    UINT one[] = {1, 1, 1, 1, 1, 1, 1, 1};
    context->UpdateSubresource(arguments, 0, nullptr, one, 0, 0);
    context->CopyStructureCount(arguments, 4, uMore);
    got = contents<uint32_t>(arguments);
    CHECK(got[0] == 1 && got[1] == 6);
    // As many groups as there were numbers.
    context->CSSetShader(ticks, nullptr, 0);
    context->DispatchIndirect(arguments, 4);
    context->CopyStructureCount(arguments, 0, uCounted);
    CHECK(contents<uint32_t>(arguments)[0] == 48);
}

TEST(threads_in_a_group) {
    const char* source = R"(
        groupshared uint sum; groupshared uint kept[64]; RWStructuredBuffer<uint> o : register(u0);
        [numthreads(8, 8, 1)] void cs(uint3 g : SV_GroupID, uint i : SV_GroupIndex, uint3 t : SV_GroupThreadID) {
            if (i == 0) sum = 0; GroupMemoryBarrierWithGroupSync();
            kept[i] = i; InterlockedAdd(sum, t.x + t.y * 8); GroupMemoryBarrierWithGroupSync();
            uint old; InterlockedExchange(o[g.x * 2], sum, old); if (i == 5) o[g.x * 2 + 1] = kept[63 - i] + g.x; })";
    auto cs = computeShader(source);
    auto out = words(6);
    auto u = uavOf(out);
    context->CSSetShader(cs, nullptr, 0);
    setUav(0, u);
    context->Dispatch(3, 1, 1);
    auto got = contents<uint32_t>(out);
    CHECK(got[0] == 2016 && got[2] == 2016 && got[4] == 2016 && got[1] == 58 && got[5] == 60);
    // One after another over the same buffer, each seeing what the last has left.
    auto more = computeShader("RWStructuredBuffer<uint> o : register(u0); [numthreads(1, 1, 1)] void cs() { o[0] = o[0] * 3 + 1; }");
    UINT zero[4] = {};
    context->ClearUnorderedAccessViewUint(u, zero);
    context->CSSetShader(more, nullptr, 0);
    for (int i = 0; i < 6; i++) context->Dispatch(1, 1, 1);
    CHECK(contents<uint32_t>(out)[0] == 364);
}

TEST(written_from_pixels) {
    const char* source = R"(RWStructuredBuffer<uint> o : register(u1); RWTexture2D<unorm float4> image : register(u2);
        float4 vs(uint id : SV_VertexID) : SV_Position { return float4(float2(id << 1 & 2, id & 2) * float2(2, -2) + float2(-1, 1), 0.5, 1); }
        float4 ps(float4 p : SV_Position) : SV_Target { InterlockedAdd(o[0], 1); image[uint2(p.xy)] = float4(0, 0, 1, 1); if (p.x > 32) discard; return 1; })";
    auto t = target();
    clear(t, 0, 0, 0, 1);
    auto out = words(4);
    D3D11_TEXTURE2D_DESC td = {64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    P<ID3D11Texture2D> image;
    OK(device->CreateTexture2D(&td, nullptr, &image));
    auto a = uavOf(out), b = uavOf(image);
    ID3D11UnorderedAccessView* views[] = {a, b};
    ID3D11RenderTargetView* color = t.view;
    drawInto(t);
    context->OMSetRenderTargetsAndUnorderedAccessViews(1, &color, nullptr, 1, 2, views, nullptr);
    auto vs = vertexShader(source);
    auto ps = pixelShader(source);
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->Draw(3, 0);
    CHECK(contents<uint32_t>(out)[0] == 4096);
    PIXEL(look(image), 50, 50, 0, 0, 255, 255);
    auto p = look(t.texture);
    PIXEL(p, 10, 10, 255, 255, 255, 255);
    PIXEL(p, 50, 10, 0, 0, 0, 255);
}

TEST(clears_of_buffers) {
    auto b = buffer(nullptr, 64, D3D11_BIND_UNORDERED_ACCESS);
    D3D11_UNORDERED_ACCESS_VIEW_DESC d = {};
    d.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    d.Format = DXGI_FORMAT_R16G16_UINT;
    d.Buffer = {4, 4, 0};
    auto u = uavOf(b, &d);
    UINT v[] = {1, 2, 3, 4};
    context->ClearUnorderedAccessViewUint(u, v);
    auto got = contents<uint32_t>(b);
    CHECK(got[3] == 0 && got[4] == 0x20001 && got[7] == 0x20001 && got[8] == 0);
    d.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    d.Buffer = {1, 2, 0};
    u = uavOf(b, &d);
    float f[] = {1, 2, 3, 4};
    context->ClearUnorderedAccessViewFloat(u, f);
    auto floats = contents<float>(b);
    CHECK(floats[4] == 1 && floats[7] == 4 && floats[11] == 4 && floats[12] == 0);
}

TEST(derivatives_and_interpolation) {
    const char* source = R"(
        struct V { float4 p : SV_Position; float2 t : T; nointerpolation uint id : ID; noperspective float n : N; };
        V vs(uint id : SV_VertexID) { V v; v.t = float2(id << 1 & 2, id & 2); v.p = float4(v.t * float2(2, -2) + float2(-1, 1), 0.5, 1); v.id = id + 40; v.n = v.t.x; return v; }
        float4 ps(V v, bool front : SV_IsFrontFace, uint prim : SV_PrimitiveID) : SV_Target { return float4(ddx(v.t.x) * 64, -ddy(v.p.y) + 1, v.id / 255.0, front && prim == 0 && abs(v.n - v.t.x) < 0.001); })";
    auto t = target();
    drawInto(t);
    auto vs = vertexShader(source);
    auto ps = pixelShader(source);
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->Draw(3, 0);
    PIXEL(look(t.texture), 20, 20, 255, 0, 40, 255);
}
