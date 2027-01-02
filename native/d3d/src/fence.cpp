#include "fence.h"

#include "apart.h"
#include "device.h"
#include "log.h"

#include <algorithm>
#include <map>

namespace gd {

struct FenceState : std::enable_shared_from_this<FenceState> {
    FenceState(std::shared_ptr<Gpu> gpu, uint64_t initial) : gpu(std::move(gpu)), value(initial) {}
    struct Pending {
        uint64_t value, submission;
    };
    struct Waiting {
        uint64_t value;
        HANDLE event;
    };
    const std::shared_ptr<Gpu> gpu;
    Mutex lock;
    uint64_t value;
    std::vector<Pending> pending;  // in the order of their submissions
    std::vector<Waiting> waiting;
    bool watched = false;  // a thread waits for the chip on behalf of those that wait
    uint32_t number = 0;   // for a handle

    // Takes over what the chip has finished, and wakes who waited for that. Under the lock.
    void update() {
        const uint64_t done = gpu->completed();
        size_t taken = 0;
        while (taken < pending.size() && pending[taken].submission <= done) value = pending[taken++].value;
        pending.erase(pending.begin(), pending.begin() + taken);
        std::erase_if(waiting, [this](const Waiting& w) {
            if (w.value > value) return false;
            SetEvent(w.event);
            return true;
        });
    }
    // Under the lock.
    void watch();
};

namespace {

DWORD WINAPI watcher(void* given) {
    const std::unique_ptr<std::shared_ptr<FenceState>> held(static_cast<std::shared_ptr<FenceState>*>(given));
    FenceState& state = **held;
    for (;;) {
        uint64_t next;
        {
            Guard guard(state.lock);
            state.update();
            // With nothing signalled that is still to come, the next signal starts a watcher anew.
            if (state.waiting.empty() || state.pending.empty() || state.gpu->lost) {
                state.watched = false;
                return 0;
            }
            next = state.pending.front().submission;
        }
        state.gpu->wait(next);
    }
}

struct Names {
    Mutex lock;
    std::map<uint32_t, std::weak_ptr<FenceState>> fences;
    uint32_t last = 0;
};
Names& names() {
    // Never destroyed: fences may still be let go of while the program ends.
    static Names& all = *new Names;
    return all;
}

struct FenceName {
    char mark[8];
    DWORD process;
    uint32_t number;
};
constexpr char MARK[8] = {'g', 'd', 'f', 'e', 'n', 'c', 'e', '1'};

}  // namespace

void FenceState::watch() {
    if (watched || waiting.empty() || pending.empty()) return;
    auto held = new std::shared_ptr<FenceState>(shared_from_this());
    if (HANDLE thread = startThread(watcher, held, 64 << 10)) {
        watched = true;
        CloseHandle(thread);
    } else {
        delete held;
        GD_LOG_SOME("no thread to wait for a fence");
    }
}

std::shared_ptr<FenceState> makeFenceState(std::shared_ptr<Gpu> gpu, uint64_t initial) {
    return std::make_shared<FenceState>(std::move(gpu), initial);
}

void signalFence(const std::shared_ptr<FenceState>& state, uint64_t value, uint64_t submission) {
    Guard guard(state->lock);
    state->pending.push_back({value, submission});
    state->update();
    state->watch();
}

std::shared_ptr<FenceState> sharedFence(HANDLE handle) {
    FenceName name = {};
    if (const void* seen = MapViewOfFile(handle, FILE_MAP_READ, 0, 0, sizeof name)) {
        memcpy(&name, seen, sizeof name);
        UnmapViewOfFile(seen);
    }
    if (memcmp(name.mark, MARK, sizeof MARK) || name.process != GetCurrentProcessId()) return nullptr;
    auto& all = names();
    Guard guard(all.lock);
    auto known = all.fences.find(name.number);
    return known == all.fences.end() ? nullptr : known->second.lock();
}

HRESULT Fence::CreateSharedHandle(const SECURITY_ATTRIBUTES* attributes, DWORD, LPCWSTR name, HANDLE* out) {
    if (!out) return E_INVALIDARG;
    *out = nullptr;
    if (!(flags_ & D3D11_FENCE_FLAG_SHARED)) return E_INVALIDARG;
    HANDLE made = CreateFileMappingW(INVALID_HANDLE_VALUE, const_cast<SECURITY_ATTRIBUTES*>(attributes), PAGE_READWRITE, 0, sizeof(FenceName), name);
    if (!made) return HRESULT_FROM_WIN32(GetLastError());
    if (name && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(made);
        return DXGI_ERROR_NAME_ALREADY_EXISTS;
    }
    void* to = MapViewOfFile(made, FILE_MAP_WRITE, 0, 0, sizeof(FenceName));
    if (!to) {
        CloseHandle(made);
        return E_OUTOFMEMORY;
    }
    FenceName is = {{}, GetCurrentProcessId(), 0};
    memcpy(is.mark, MARK, sizeof MARK);
    {
        auto& all = names();
        Guard guard(all.lock);
        if (!state->number) {
            state->number = ++all.last;
            all.fences[state->number] = state;
        }
        is.number = state->number;
    }
    memcpy(to, &is, sizeof is);
    UnmapViewOfFile(to);
    *out = made;
    return S_OK;
}

UINT64 Fence::GetCompletedValue() {
    Guard guard(state->lock);
    state->update();
    return state->gpu->lost ? UINT64_MAX : state->value;
}

HRESULT Fence::SetEventOnCompletion(UINT64 value, HANDLE event) {
    // Without an event the call itself waits.
    const HANDLE own = event ? nullptr : CreateEventA(nullptr, TRUE, FALSE, nullptr);
    if (!event && !own) return E_OUTOFMEMORY;
    {
        Guard guard(state->lock);
        state->update();
        if (state->value >= value || state->gpu->lost) {
            SetEvent(event ? event : own);
        } else {
            state->waiting.push_back({value, event ? event : own});
            state->watch();
        }
    }
    if (own) {
        WaitForSingleObject(own, INFINITE);
        {
            Guard guard(state->lock);
            std::erase_if(state->waiting, [own](const FenceState::Waiting& w) { return w.event == own; });
        }
        CloseHandle(own);
    }
    return S_OK;
}

}  // namespace gd
