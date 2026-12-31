// What a game keeps with an object of Direct3D 10 or 11.
#pragma once
#include "front.h"

#include "../../src/com.h"

namespace gd::split {
namespace {

// ================ What is kept with an object ================

// T is what the methods are of, which the headers name once for all its kinds.
template <Family F, class T>
struct Private {
    static HRESULT STDMETHODCALLTYPE setObject(Front* self, REFGUID name, const IUnknown* object) {
        now<F, &T::SetPrivateData>(self, &name, 0u, 0u);
        keep(self, name, const_cast<IUnknown*>(object));
        return S_OK;
    }
    static HRESULT STDMETHODCALLTYPE set(Front* self, REFGUID name, UINT size, const void* data) {
        keep(self, name, nullptr);
        return HRESULT(now<F, &T::SetPrivateData>(self, &name, size, data));
    }
    static HRESULT STDMETHODCALLTYPE get(Front* self, REFGUID name, UINT* size, void* data) {
        Com<IUnknown> object;
        *object.put() = kept(self, name);
        if (!object) return HRESULT(now<F, &T::GetPrivateData>(self, &name, size, data));
        if (!size) return E_INVALIDARG;
        const UINT room = std::exchange(*size, UINT(sizeof(IUnknown*)));
        if (!data) return S_OK;
        if (room < sizeof(IUnknown*)) return DXGI_ERROR_MORE_DATA;
        *static_cast<IUnknown**>(data) = object.take();
        return S_OK;
    }
    static void put(Table& t) {
        t.put<F, &T::SetPrivateData>(&set);
        t.put<F, &T::SetPrivateDataInterface>(&setObject);
        t.put<F, &T::GetPrivateData>(&get);
    }
};

}  // namespace
}  // namespace gd::split
