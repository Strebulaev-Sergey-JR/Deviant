// What came to Direct3D 11 late or is rarely used: fences, numbers of double length and classes chosen at binding.
#include "check.h"

TEST(fences) {
    P<ID3D11Device5> five;
    P<ID3D11DeviceContext4> four;
    OK(device->QueryInterface(__uuidof(ID3D11Device5), reinterpret_cast<void**>(&five)));
    OK(context->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(&four)));
    P<ID3D11Fence> fence;
    OK(five->CreateFence(3, D3D11_FENCE_FLAG_SHARED, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&fence)));
    CHECK(fence->GetCompletedValue() == 3);
    HANDLE event = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    // Asked for before it is signalled.
    OK(fence->SetEventOnCompletion(0x100000005ull, event));
    CHECK(WaitForSingleObject(event, 0) == WAIT_TIMEOUT);
    OK(four->Signal(fence, 0x100000005ull));
    context->Flush();
    CHECK(WaitForSingleObject(event, 10000) == WAIT_OBJECT_0);
    CHECK(fence->GetCompletedValue() == 0x100000005ull);
    // Without an event the call waits by itself.
    OK(four->Signal(fence, 0x100000007ull));
    OK(fence->SetEventOnCompletion(0x100000007ull, nullptr));
    CHECK(fence->GetCompletedValue() == 0x100000007ull);
    OK(four->Wait(fence, 0x100000007ull));

    HANDLE handle = nullptr;
    OK(fence->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &handle));
    P<ID3D11Fence> other;
    OK(five->OpenSharedFence(handle, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&other)));
    CHECK(other->GetCompletedValue() == 0x100000007ull);
    CloseHandle(handle);
    CloseHandle(event);
}

TEST(double_precision) {
    D3D11_FEATURE_DATA_DOUBLES doubles = {};
    D3D11_FEATURE_DATA_D3D11_OPTIONS options = {};
    OK(device->CheckFeatureSupport(D3D11_FEATURE_DOUBLES, &doubles, sizeof doubles));
    OK(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof options));
    // A chip without such numbers says so, and that is all there is to try.
    if (!doubles.DoublePrecisionFloatShaderOps) return;
    const uint32_t in[] = {3, uint32_t(-7)};
    auto cs = computeShader(
        "StructuredBuffer<int> in_ : register(t0); RWStructuredBuffer<uint> o : register(u0);\n"
        "[numthreads(1, 1, 1)] void cs() {\n"
        "precise double a = (double)in_[0]; precise double b = (double)in_[1];\n"
        // 1 + 2^-40 is lost in a number of 32 bits.
        "precise double sum = 1.0 + a * 0.0000000000009094947017729282;\n"
        "o[0] = (uint)((float)((sum - 1.0) * 1099511627776.0) * 1000);\n"
        "uint low, high; asuint(a * b, low, high); o[1] = low; o[2] = high;\n"
        "asuint(max(a, b) + min(a, b), low, high); o[3] = high;\n"
        "o[4] = a > b ? 1 : 2; o[5] = a == b ? 1 : 2;\n"
        "o[6] = (uint)asint((float)(-b)); o[7] = (uint)(int)(float)(a + b);\n"
        "double2 two = double2(a, b) * double2(b, b); o[8] = (uint)(float)two.y; o[9] = (uint)(int)(float)two.x;\n"
        "}");
    auto from = buffer(in, sizeof in, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4);
    auto to = buffer(nullptr, 40, D3D11_BIND_UNORDERED_ACCESS, D3D11_USAGE_DEFAULT, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4);
    P<ID3D11ShaderResourceView> view;
    P<ID3D11UnorderedAccessView> out;
    OK(device->CreateShaderResourceView(from, nullptr, &view));
    OK(device->CreateUnorderedAccessView(to, nullptr, &out));
    context->CSSetShader(cs, nullptr, 0);
    context->CSSetShaderResources(0, 1, &view);
    context->CSSetUnorderedAccessViews(0, 1, &out, nullptr);
    context->Dispatch(1, 1, 1);
    auto got = contents<uint32_t>(to);
    // -21 and -4 as their halves.
    const uint32_t want[10] = {3000, 0, 0xC0350000, 0xC0100000, 1, 2, 0x40E00000, uint32_t(-4), 49, uint32_t(-21)};
    for (int i = 0; i < 10; i++)
        if (got[i] != want[i]) FAIL("number %d is %08x, not %08x", i, got[i], want[i]);
}
