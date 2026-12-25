// What Direct3D 8 and 9 have in common, seen by a game whose engine is on the other side.
#pragma once
#include "front.h"

#include "../../src/com.h"

namespace gd::split {

// ---- What is set ----
// Whatever may be wrong goes over at once, for the engine to say so.

// The numbers of scenes mean nothing to the engine.
inline HRESULT STDMETHODCALLTYPE nothing(Front*) { return D3D_OK; }

// A method that takes one thing by its address, or one with a number before it.
template <Family F, auto M>
struct Given;
template <Family F, class D, class T, HRESULT (STDMETHODCALLTYPE D::*M)(const T*)>
struct Given<F, M> {
    static HRESULT STDMETHODCALLTYPE set(Front* self, const T* thing) {
        if (!thing) return D3DERR_INVALIDCALL;
        later<F, M>(self, Data{thing, sizeof *thing});
        return D3D_OK;
    }
};
template <Family F, class D, class N, class T, HRESULT (STDMETHODCALLTYPE D::*M)(N, const T*)>
struct Given<F, M> {
    static HRESULT STDMETHODCALLTYPE set(Front* self, N number, const T* thing) {
        if (!thing) return D3DERR_INVALIDCALL;
        later<F, M>(self, number, Data{thing, sizeof *thing});
        return D3D_OK;
    }
};

// D is the interface of the device.
template <Family F, class D, class Rect, class Light>
struct Older {
    static HRESULT STDMETHODCALLTYPE clear(Front* self, DWORD count, const Rect* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil) {
        if (count > MOST_BYTES / sizeof(Rect) || (count && !rects)) return HRESULT(now<F, &D::Clear>(self, count, rects, flags, color, z, stencil));
        later<F, &D::Clear>(self, count, Data{count ? rects : nullptr, uint32_t(count * sizeof(Rect))}, flags, color, z, stencil);
        return D3D_OK;
    }
    static HRESULT STDMETHODCALLTYPE setLight(Front* self, DWORD index, const Light* l) {
        if (!l || uint32_t(l->Type) < 1 || uint32_t(l->Type) > 3) return D3DERR_INVALIDCALL;
        later<F, &D::SetLight>(self, index, Data{l, sizeof *l});
        return D3D_OK;
    }
    static HRESULT STDMETHODCALLTYPE setClipPlane(Front* self, DWORD index, const float* plane) {
        if (!plane || index >= 6) return D3DERR_INVALIDCALL;
        later<F, &D::SetClipPlane>(self, index, Data{plane, 16});
        return D3D_OK;
    }

    // ---- Drawing ----
    // The kinds of primitive have the same numbers in both.

    static UINT verticesOf(uint32_t type, UINT count) {
        switch (type) {
        case D3DPT_POINTLIST: return count;
        case D3DPT_LINELIST: return count * 2;
        case D3DPT_LINESTRIP: return count + 1;
        case D3DPT_TRIANGLELIST: return count * 3;
        case D3DPT_TRIANGLESTRIP:
        case D3DPT_TRIANGLEFAN: return count + 2;
        default: return 0;
        }
    }
    template <class Type>
    static HRESULT STDMETHODCALLTYPE drawGiven(Front* self, Type type, UINT count, const void* data, UINT stride) {
        const uint64_t bytes = uint64_t(verticesOf(type, count)) * stride;
        if (!data || !count || !bytes || bytes > MOST_BYTES) return HRESULT(now<F, &D::DrawPrimitiveUP>(self, type, count, data, stride));
        later<F, &D::DrawPrimitiveUP>(self, type, count, Data{data, uint32_t(bytes)}, stride);
        return D3D_OK;
    }
    template <class Type, class Format>
    static HRESULT STDMETHODCALLTYPE drawGivenIndexed(Front* self, Type type, UINT least, UINT vertices, UINT count, const void* indices, Format format,
                                                      const void* data, UINT stride) {
        const uint64_t bytes = uint64_t(vertices) * stride, more = uint64_t(verticesOf(type, count)) * (uint32_t(format) == D3DFMT_INDEX32 ? 4 : 2);
        if (!data || !indices || !count || least || !bytes || !more || bytes + more > MOST_BYTES)
            return HRESULT(now<F, &D::DrawIndexedPrimitiveUP>(self, type, least, vertices, count, indices, format, data, stride));
        later<F, &D::DrawIndexedPrimitiveUP>(self, type, least, vertices, count, Data{indices, uint32_t(more)}, format, Data{data, uint32_t(bytes)}, stride);
        return D3D_OK;
    }

    static void put(Table& t) {
        t.put<F, &D::BeginScene>(&nothing);
        t.put<F, &D::EndScene>(&nothing);
        t.put<F, &D::Clear>(&clear);
        t.put<F, &D::SetLight>(&setLight);
        t.put<F, &D::SetClipPlane>(&setClipPlane);
        t.put<F, &D::SetTransform>(&Given<F, &D::SetTransform>::set);
        t.put<F, &D::MultiplyTransform>(&Given<F, &D::MultiplyTransform>::set);
        t.put<F, &D::SetViewport>(&Given<F, &D::SetViewport>::set);
        t.put<F, &D::SetMaterial>(&Given<F, &D::SetMaterial>::set);
        t.put<F, &D::DrawPrimitiveUP>(&drawGiven);
        t.put<F, &D::DrawIndexedPrimitiveUP>(&drawGivenIndexed);
        t.wait<F, &D::SetRenderState, &D::SetTexture, &D::SetTextureStageState, &D::LightEnable, &D::SetVertexShader, &D::SetPixelShader, &D::DrawPrimitive,
               &D::DrawIndexedPrimitive>();
    }
};

// Numbers for shaders; EACH is how many bytes one takes, and MOST how many there are.
template <Family F, auto M, UINT MOST, UINT EACH, class N, class T>
HRESULT STDMETHODCALLTYPE setNumbers(Front* self, N start, const T* data, N count) {
    if (!data || start >= MOST || count > MOST - start) return HRESULT(now<F, M>(self, start, data, count));
    later<F, M>(self, start, Data{data, uint32_t(count * EACH)}, count);
    return D3D_OK;
}

// ---- Vertices and indices ----

// Games that write what they draw next behind what they have drawn before do so for nearly each draw. Until
// the buffer is emptied all of that lies in one place, so the engine is told of it but not asked.
template <Family F, class T>
struct Written {
    template <class Byte>
    static HRESULT STDMETHODCALLTYPE lock(Front* self, UINT offset, UINT count, Byte** out, DWORD flags) {
        const bool empties = flags & D3DLOCK_DISCARD, reads = flags & D3DLOCK_READONLY;
        if (self->place && (flags & D3DLOCK_NOOVERWRITE) && !empties && !reads && out && offset < self->size) {
            const uint32_t nowhere = 0;
            later<F, &T::Lock>(self, offset, count, Data{&nowhere, sizeof nowhere}, flags);
            *out = at<Byte>(self->place + offset);
            self->locks++;
            return D3D_OK;
        }
        const HRESULT hr = HRESULT(now<F, &T::Lock>(self, offset, count, out, flags));
        // Otherwise the engine may have given a copy.
        const bool known = SUCCEEDED(hr) && self->dynamic && empties && !reads && (self->place || !self->locks);
        self->place = known ? addressOf(*out) - offset : 0;
        if (SUCCEEDED(hr)) self->locks++;
        return hr;
    }
    static HRESULT STDMETHODCALLTYPE unlock(Front* self) {
        if (self->locks) self->locks--;
        later<F, &T::Unlock>(self);
        return D3D_OK;
    }
    static void put(Table& t) {
        t.put<F, &T::Lock>(&lock);
        t.put<F, &T::Unlock>(&unlock);
    }
};

// ---- What is kept with an object ----

template <Family F, class T>
struct Private {
    static HRESULT STDMETHODCALLTYPE set(Front* self, REFGUID name, const void* data, DWORD size, DWORD flags) {
        if (flags & D3DSPD_IUNKNOWN) {
            if (size != sizeof(IUnknown*)) return D3DERR_INVALIDCALL;
            now<F, &T::FreePrivateData>(self, &name);
            keep(self, name, static_cast<IUnknown*>(const_cast<void*>(data)));
            return D3D_OK;
        }
        keep(self, name, nullptr);
        return HRESULT(now<F, &T::SetPrivateData>(self, &name, data, size, flags));
    }
    static HRESULT STDMETHODCALLTYPE get(Front* self, REFGUID name, void* data, DWORD* size) {
        Com<IUnknown> object;
        *object.put() = kept(self, name);
        if (!object) return HRESULT(now<F, &T::GetPrivateData>(self, &name, data, size));
        if (!size) return D3DERR_INVALIDCALL;
        const DWORD room = std::exchange(*size, DWORD(sizeof(IUnknown*)));
        if (!data) return D3D_OK;
        if (room < sizeof(IUnknown*)) return D3DERR_MOREDATA;
        *static_cast<IUnknown**>(data) = object.take();
        return D3D_OK;
    }
    static HRESULT STDMETHODCALLTYPE free(Front* self, REFGUID name) {
        keep(self, name, nullptr);
        return HRESULT(now<F, &T::FreePrivateData>(self, &name));
    }
    static void put(Table& t) {
        t.put<F, &T::SetPrivateData>(&set);
        t.put<F, &T::GetPrivateData>(&get);
        t.put<F, &T::FreePrivateData>(&free);
    }
};

}  // namespace gd::split
