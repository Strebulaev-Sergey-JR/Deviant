// Reference counts and the parts of COM every object shares.
#pragma once
#include "vk.h"

#include <d3d11_4.h>
#include <dxgi1_6.h>

#include <atomic>
#include <cstring>
#include <utility>
#include <vector>

#include "gpu.h"

namespace gd {

// Held by this code itself, apart from what the game holds: a texture that is bound stays alive
// after the game has let go of it.
class Counted {
public:
    void hold() { held_.fetch_add(1, std::memory_order_relaxed); }
    // For one that is only known by its address: false when it is already on its way out.
    bool tryHold() {
        uint32_t held = held_.load(std::memory_order_relaxed);
        while (held && !held_.compare_exchange_weak(held, held + 1, std::memory_order_acquire, std::memory_order_relaxed)) {}
        return held;
    }
    void drop() {
        if (held_.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this;
    }

protected:
    virtual ~Counted() = default;

private:
    std::atomic<uint32_t> held_ = 0;
};

template <class T>
class Ref {
public:
    Ref() = default;
    Ref(T* p) : p_(p) {
        if (p_) p_->hold();
    }
    Ref(const Ref& o) : Ref(o.p_) {}
    Ref(Ref&& o) noexcept : p_(std::exchange(o.p_, nullptr)) {}
    ~Ref() {
        if (p_) p_->drop();
    }
    Ref& operator=(Ref o) noexcept {
        std::swap(p_, o.p_);
        return *this;
    }
    T* operator->() const { return p_; }
    T& operator*() const { return *p_; }
    T* get() const { return p_; }
    explicit operator bool() const { return p_; }
    bool operator==(const T* o) const { return p_ == o; }

private:
    T* p_ = nullptr;
};

// The same for what follows only COM's own count.
template <class T>
class Com {
public:
    Com() = default;
    Com(T* p) : p_(p) {
        if (p_) p_->AddRef();
    }
    Com(const Com& o) : Com(o.p_) {}
    Com(Com&& o) noexcept : p_(std::exchange(o.p_, nullptr)) {}
    ~Com() {
        if (p_) p_->Release();
    }
    Com& operator=(Com o) noexcept {
        std::swap(p_, o.p_);
        return *this;
    }
    T* operator->() const { return p_; }
    T* get() const { return p_; }
    T** put() {
        *this = Com();
        return &p_;
    }
    T* take() { return std::exchange(p_, nullptr); }
    explicit operator bool() const { return p_; }

private:
    T* p_ = nullptr;
};

template <class T>
T* referenced(T* p) {
    if (p) p->AddRef();
    return p;
}

// What a game keeps with an object under a name of its own.
class PrivateData {
public:
    ~PrivateData() { clear(); }
    HRESULT get(REFGUID guid, UINT* size, void* data);
    HRESULT set(REFGUID guid, UINT size, const void* data);
    HRESULT set(REFGUID guid, const IUnknown* object);
    void clear();

private:
    struct Entry {
        GUID guid;
        std::vector<uint8_t> bytes;
        IUnknown* object = nullptr;
    };
    Mutex lock_;
    std::vector<Entry> entries_;
};

// Answers QueryInterface with the first of the named interfaces that was asked for.
template <class First, class... Rest, class Self>
HRESULT answer(Self* self, REFIID iid, void** out) {
    if (!out) return E_POINTER;
    // Only the first call, with the whole list, can meet this one: it names what the object is.
    if (iid == __uuidof(First) || iid == __uuidof(IUnknown)) {
        *out = static_cast<First*>(self);
        static_cast<First*>(self)->AddRef();
        return S_OK;
    }
    if constexpr (sizeof...(Rest)) return answer<Rest...>(self, iid, out);
    *out = nullptr;
    if constexpr (requires { self->face(iid, out); }) return self->face(iid, out);
    return E_NOINTERFACE;
}

}  // namespace gd
