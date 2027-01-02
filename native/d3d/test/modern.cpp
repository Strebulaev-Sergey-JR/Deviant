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
