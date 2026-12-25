// Direct3D 9 as a game sees it whose engine is on the other side.
#include "front.h"

#include "../../src/com.h"

namespace gd::split {
namespace {

using D = IDirect3DDevice9Ex;

template <auto M, class... A>
HRESULT wait(Front* self, A... a) {
    later<Family::Device9, M>(self, a...);
    return D3D_OK;
}
template <auto M, class... A>
HRESULT ask(Front* self, A... a) {
    return HRESULT(now<Family::Device9, M>(self, a...));
}

// The numbers of scenes mean nothing to the engine.
HRESULT STDMETHODCALLTYPE nothing(Front*) { return D3D_OK; }

// ---- What is set ----
// Whatever may be wrong goes over at once, for the engine to say so.

HRESULT STDMETHODCALLTYPE clear(Front* self, DWORD count, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil) {
    if (count > MOST_BYTES / sizeof(D3DRECT) || (count && !rects)) return ask<&D::Clear>(self, count, rects, flags, color, z, stencil);
    return wait<&D::Clear>(self, count, Data{count ? rects : nullptr, UINT(count * sizeof(D3DRECT))}, flags, color, z, stencil);
}
HRESULT STDMETHODCALLTYPE setTransform(Front* self, D3DTRANSFORMSTATETYPE type, const D3DMATRIX* m) {
    return m ? wait<&D::SetTransform>(self, type, Data{m, sizeof *m}) : D3DERR_INVALIDCALL;
}
HRESULT STDMETHODCALLTYPE multiplyTransform(Front* self, D3DTRANSFORMSTATETYPE type, const D3DMATRIX* m) {
    return m ? wait<&D::MultiplyTransform>(self, type, Data{m, sizeof *m}) : D3DERR_INVALIDCALL;
}
HRESULT STDMETHODCALLTYPE setViewport(Front* self, const D3DVIEWPORT9* v) { return v ? wait<&D::SetViewport>(self, Data{v, sizeof *v}) : D3DERR_INVALIDCALL; }
HRESULT STDMETHODCALLTYPE setScissors(Front* self, const RECT* r) { return r ? wait<&D::SetScissorRect>(self, Data{r, sizeof *r}) : D3DERR_INVALIDCALL; }
HRESULT STDMETHODCALLTYPE setMaterial(Front* self, const D3DMATERIAL9* m) { return m ? wait<&D::SetMaterial>(self, Data{m, sizeof *m}) : D3DERR_INVALIDCALL; }
HRESULT STDMETHODCALLTYPE setLight(Front* self, DWORD index, const D3DLIGHT9* l) {
    if (!l || l->Type < D3DLIGHT_POINT || l->Type > D3DLIGHT_DIRECTIONAL) return D3DERR_INVALIDCALL;
    return wait<&D::SetLight>(self, index, Data{l, sizeof *l});
}
HRESULT STDMETHODCALLTYPE setClipPlane(Front* self, DWORD index, const float* plane) {
    return plane && index < 6 ? wait<&D::SetClipPlane>(self, index, Data{plane, 16}) : D3DERR_INVALIDCALL;
}
HRESULT STDMETHODCALLTYPE setStream(Front* self, UINT index, IDirect3DVertexBuffer9* buffer, UINT offset, UINT stride) {
    return index < 16 ? wait<&D::SetStreamSource>(self, index, buffer, offset, stride) : D3DERR_INVALIDCALL;
}
HRESULT STDMETHODCALLTYPE setFrequency(Front* self, UINT index, UINT frequency) {
    if (index >= 16 || !frequency || (!index && (frequency & D3DSTREAMSOURCE_INSTANCEDATA))) return D3DERR_INVALIDCALL;
    return wait<&D::SetStreamSourceFreq>(self, index, frequency);
}

// Numbers for shaders; [each] is how many bytes one takes.
template <auto M, UINT MOST, UINT EACH, class T>
HRESULT STDMETHODCALLTYPE setNumbers(Front* self, UINT start, const T* data, UINT count) {
    if (!data || start >= MOST || count > MOST - start) return ask<M>(self, start, data, count);
    return wait<M>(self, start, Data{data, count * EACH}, count);
}

// ---- Drawing ----

UINT verticesOf(D3DPRIMITIVETYPE type, UINT count) {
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

HRESULT STDMETHODCALLTYPE drawGiven(Front* self, D3DPRIMITIVETYPE type, UINT count, const void* data, UINT stride) {
    const uint64_t bytes = uint64_t(verticesOf(type, count)) * stride;
    if (!data || !count || !bytes || bytes > MOST_BYTES) return ask<&D::DrawPrimitiveUP>(self, type, count, data, stride);
    return wait<&D::DrawPrimitiveUP>(self, type, count, Data{data, uint32_t(bytes)}, stride);
}
HRESULT STDMETHODCALLTYPE drawGivenIndexed(Front* self, D3DPRIMITIVETYPE type, UINT least, UINT vertices, UINT count, const void* indices, D3DFORMAT format,
                                           const void* data, UINT stride) {
    const uint64_t bytes = uint64_t(vertices) * stride, more = uint64_t(verticesOf(type, count)) * (format == D3DFMT_INDEX32 ? 4 : 2);
    if (!data || !indices || !count || least || !bytes || !more || bytes + more > MOST_BYTES)
        return ask<&D::DrawIndexedPrimitiveUP>(self, type, least, vertices, count, indices, format, data, stride);
    return wait<&D::DrawIndexedPrimitiveUP>(self, type, least, vertices, count, Data{indices, uint32_t(more)}, format, Data{data, uint32_t(bytes)}, stride);
}

// ---- Vertices and indices ----

// Games that write what they draw next behind what they have drawn before do so for nearly each draw. Until
// the buffer is emptied all of that lies in one place, so the engine is told of it but not asked.
template <Family F, class T>
struct Written {
    static HRESULT STDMETHODCALLTYPE lock(Front* self, UINT offset, UINT count, void** out, DWORD flags) {
        const bool empties = flags & D3DLOCK_DISCARD, reads = flags & D3DLOCK_READONLY;
        if (self->place && (flags & D3DLOCK_NOOVERWRITE) && !empties && !reads && out && offset < self->size) {
            const uint32_t nowhere = 0;
            later<F, &T::Lock>(self, offset, count, Data{&nowhere, sizeof nowhere}, flags);
            *out = at<void>(self->place + offset);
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
        const DWORD room = std::exchange(*size, sizeof(IUnknown*));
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

HRESULT STDMETHODCALLTYPE allThere(Front*, IDirect3DResource9**, UINT32) { return D3D_OK; }

Table tables[FAMILIES];

Table& table(Family f) { return tables[uint32_t(f)]; }

void fillDevice(Table& t) {
    constexpr Family F = Family::Device9;
    t.put<F, &D::BeginScene>(&nothing);
    t.put<F, &D::EndScene>(&nothing);
    t.put<F, &D::CheckResourceResidency>(&allThere);
    t.wait<F, &D::SetRenderState, &D::SetTexture, &D::SetTextureStageState, &D::SetSamplerState, &D::LightEnable, &D::SetVertexDeclaration, &D::SetFVF,
           &D::SetVertexShader, &D::SetPixelShader, &D::SetIndices, &D::DrawPrimitive, &D::DrawIndexedPrimitive>();
    t.put<F, &D::Clear>(&clear);
    t.put<F, &D::SetTransform>(&setTransform);
    t.put<F, &D::MultiplyTransform>(&multiplyTransform);
    t.put<F, &D::SetViewport>(&setViewport);
    t.put<F, &D::SetScissorRect>(&setScissors);
    t.put<F, &D::SetMaterial>(&setMaterial);
    t.put<F, &D::SetLight>(&setLight);
    t.put<F, &D::SetClipPlane>(&setClipPlane);
    t.put<F, &D::SetStreamSource>(&setStream);
    t.put<F, &D::SetStreamSourceFreq>(&setFrequency);
    t.put<F, &D::SetVertexShaderConstantF>(&setNumbers<&D::SetVertexShaderConstantF, 256, 16, float>);
    t.put<F, &D::SetPixelShaderConstantF>(&setNumbers<&D::SetPixelShaderConstantF, 224, 16, float>);
    t.put<F, &D::SetVertexShaderConstantI>(&setNumbers<&D::SetVertexShaderConstantI, 16, 16, int>);
    t.put<F, &D::SetPixelShaderConstantI>(&setNumbers<&D::SetPixelShaderConstantI, 16, 16, int>);
    t.put<F, &D::SetVertexShaderConstantB>(&setNumbers<&D::SetVertexShaderConstantB, 16, 4, WINBOOL>);
    t.put<F, &D::SetPixelShaderConstantB>(&setNumbers<&D::SetPixelShaderConstantB, 16, 4, WINBOOL>);
    t.put<F, &D::DrawPrimitiveUP>(&drawGiven);
    t.put<F, &D::DrawIndexedPrimitiveUP>(&drawGivenIndexed);
}

}  // namespace

void fillTables(uint32_t (&out)[FAMILIES + 1]) {
#define X(name, methods, waits) table(Family::name).fill<Family::name>();
    GD_FAMILIES_9(X)
#undef X
    fillDevice(table(Family::Device9));
    Written<Family::Vertices9, IDirect3DVertexBuffer9>::put(table(Family::Vertices9));
    Written<Family::Indices9, IDirect3DIndexBuffer9>::put(table(Family::Indices9));
    table(Family::Flat9).wait<Family::Flat9, &IDirect3DTexture9::UnlockRect>();
    table(Family::Cube9).wait<Family::Cube9, &IDirect3DCubeTexture9::UnlockRect>();
    table(Family::Deep9).wait<Family::Deep9, &IDirect3DVolumeTexture9::UnlockBox>();
    table(Family::Surface9).wait<Family::Surface9, &IDirect3DSurface9::UnlockRect>();
    table(Family::Volume9).wait<Family::Volume9, &IDirect3DVolume9::UnlockBox>();
    table(Family::StateBlock9).wait<Family::StateBlock9, &IDirect3DStateBlock9::Capture, &IDirect3DStateBlock9::Apply>();
    table(Family::Query9).wait<Family::Query9, &IDirect3DQuery9::Issue>();
    Private<Family::Vertices9, IDirect3DVertexBuffer9>::put(table(Family::Vertices9));
    Private<Family::Indices9, IDirect3DIndexBuffer9>::put(table(Family::Indices9));
    Private<Family::Flat9, IDirect3DTexture9>::put(table(Family::Flat9));
    Private<Family::Cube9, IDirect3DCubeTexture9>::put(table(Family::Cube9));
    Private<Family::Deep9, IDirect3DVolumeTexture9>::put(table(Family::Deep9));
    Private<Family::Surface9, IDirect3DSurface9>::put(table(Family::Surface9));
    Private<Family::Volume9, IDirect3DVolume9>::put(table(Family::Volume9));
#define X(name, methods, waits) out[uint32_t(Family::name)] = table(Family::name);
    GD_FAMILIES_9(X)
#undef X
}

IDirect3D9Ex* create9(bool extended) {
    const uint32_t words[] = {extended};
    return at<IDirect3D9Ex>(uint32_t(cross(CREATE_9, words)));
}

}  // namespace gd::split
