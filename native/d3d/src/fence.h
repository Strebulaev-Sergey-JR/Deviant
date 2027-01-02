// Fences: numbers that the chip raises once it has finished what came before.
#pragma once
#include "resource.h"

#include <memory>

namespace gd {

// What a fence and the ones opened from its handle have in common.
struct FenceState;

std::shared_ptr<FenceState> makeFenceState(std::shared_ptr<Gpu> gpu, uint64_t initial);
// For the recording thread: [value] is the fence's once the chip is done with [submission].
void signalFence(const std::shared_ptr<FenceState>& state, uint64_t value, uint64_t submission);
// The fence that a handle of CreateSharedHandle stands for, or nothing.
std::shared_ptr<FenceState> sharedFence(HANDLE handle);

class Fence final : public Child<ID3D11Fence> {
public:
    Fence(Device* device, std::shared_ptr<FenceState> state, D3D11_FENCE_FLAG flags) : Child(device), state(std::move(state)), flags_(flags) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<ID3D11Fence, ID3D11DeviceChild>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE CreateSharedHandle(const SECURITY_ATTRIBUTES* attributes, DWORD access, LPCWSTR name, HANDLE* out) override;
    UINT64 STDMETHODCALLTYPE GetCompletedValue() override;
    HRESULT STDMETHODCALLTYPE SetEventOnCompletion(UINT64 value, HANDLE event) override;

    const std::shared_ptr<FenceState> state;

private:
    const D3D11_FENCE_FLAG flags_;
};

}  // namespace gd
