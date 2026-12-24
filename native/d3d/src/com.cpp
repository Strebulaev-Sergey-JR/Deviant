#include "com.h"

namespace gd {

HRESULT PrivateData::get(REFGUID guid, UINT* size, void* data) {
    if (!size) return E_INVALIDARG;
    Guard guard(lock_);
    for (auto& e : entries_) {
        if (e.guid != guid) continue;
        UINT needed = e.object ? UINT(sizeof(IUnknown*)) : UINT(e.bytes.size());
        UINT room = *size;
        *size = needed;
        if (!data) return S_OK;
        if (room < needed) return DXGI_ERROR_MORE_DATA;
        if (e.object) {
            e.object->AddRef();
            memcpy(data, &e.object, sizeof e.object);
        } else {
            memcpy(data, e.bytes.data(), needed);
        }
        return S_OK;
    }
    *size = 0;
    return DXGI_ERROR_NOT_FOUND;
}

HRESULT PrivateData::set(REFGUID guid, UINT size, const void* data) {
    IUnknown* old = nullptr;
    {
        Guard guard(lock_);
        for (size_t i = 0; i < entries_.size(); i++) {
            if (entries_[i].guid != guid) continue;
            old = entries_[i].object;
            entries_.erase(entries_.begin() + ptrdiff_t(i));
            break;
        }
        if (data) {
            auto bytes = static_cast<const uint8_t*>(data);
            entries_.push_back({guid, {bytes, bytes + size}, nullptr});
        }
    }
    if (old) old->Release();
    return S_OK;
}

HRESULT PrivateData::set(REFGUID guid, const IUnknown* object) {
    set(guid, 0, nullptr);
    if (!object) return S_OK;
    auto kept = const_cast<IUnknown*>(object);
    kept->AddRef();
    Guard guard(lock_);
    entries_.push_back({guid, {}, kept});
    return S_OK;
}

void PrivateData::clear() {
    for (auto& e : entries_)
        if (e.object) e.object->Release();
    entries_.clear();
}

}  // namespace gd
