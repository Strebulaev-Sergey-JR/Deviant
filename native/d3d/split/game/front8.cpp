// Direct3D 8 as a game sees it whose engine is on the other side.
#include "older.h"

#include <algorithm>

namespace gd::split {
namespace {

using D = d8::IDirect3DDevice8;
constexpr Family DEVICE = Family::Device8;

HRESULT STDMETHODCALLTYPE setStream(Front* self, UINT index, d8::IDirect3DVertexBuffer8* buffer, UINT stride) {
    if (index >= 16) return D3DERR_INVALIDCALL;
    later<DEVICE, &D::SetStreamSource>(self, index, buffer, stride);
    return D3D_OK;
}

// Shaders are numbers here, and a game is told at once when there is none of that number.
class Numbers {
public:
    void add(Front* device, DWORD number) {
        const Guard guard(lock_);
        all_.insert(place(device, number), key(device, number));
    }
    void remove(Front* device, DWORD number) {
        const Guard guard(lock_);
        if (auto at = place(device, number); at != all_.end() && *at == key(device, number)) all_.erase(at);
    }
    bool has(Front* device, DWORD number) {
        const Guard guard(lock_);
        auto at = place(device, number);
        return at != all_.end() && *at == key(device, number);
    }

private:
    static uint64_t key(Front* device, DWORD number) { return uint64_t(addressOf(device)) << 32 | number; }
    std::vector<uint64_t>::iterator place(Front* device, DWORD number) { return std::lower_bound(all_.begin(), all_.end(), key(device, number)); }

    Mutex lock_;
    std::vector<uint64_t> all_;
};
Numbers vertexShaders, pixelShaders;

HRESULT STDMETHODCALLTYPE createVertexShader(Front* self, const DWORD* layout, const DWORD* code, DWORD* out, DWORD usage) {
    const HRESULT hr = HRESULT(now<DEVICE, &D::CreateVertexShader>(self, layout, code, out, usage));
    if (SUCCEEDED(hr)) vertexShaders.add(self, *out);
    return hr;
}
HRESULT STDMETHODCALLTYPE setVertexShader(Front* self, DWORD number) {
    // An even one says by itself what vertices consist of.
    if ((number & 1) && !vertexShaders.has(self, number)) return D3DERR_INVALIDCALL;
    later<DEVICE, &D::SetVertexShader>(self, number);
    return D3D_OK;
}
HRESULT STDMETHODCALLTYPE deleteVertexShader(Front* self, DWORD number) {
    vertexShaders.remove(self, number);
    return HRESULT(now<DEVICE, &D::DeleteVertexShader>(self, number));
}
HRESULT STDMETHODCALLTYPE createPixelShader(Front* self, const DWORD* code, DWORD* out) {
    const HRESULT hr = HRESULT(now<DEVICE, &D::CreatePixelShader>(self, code, out));
    if (SUCCEEDED(hr)) pixelShaders.add(self, *out);
    return hr;
}
HRESULT STDMETHODCALLTYPE setPixelShader(Front* self, DWORD number) {
    if (number && !pixelShaders.has(self, number)) return D3DERR_INVALIDCALL;
    later<DEVICE, &D::SetPixelShader>(self, number);
    return D3D_OK;
}
HRESULT STDMETHODCALLTYPE deletePixelShader(Front* self, DWORD number) {
    pixelShaders.remove(self, number);
    return HRESULT(now<DEVICE, &D::DeletePixelShader>(self, number));
}

Table tables[FAMILIES];

Table& table(Family f) { return tables[uint32_t(f)]; }

}  // namespace

void fillTables(uint32_t (&out)[FAMILIES + 1]) {
#define X(name, methods, waits) table(Family::name).fill<Family::name>();
    GD_FAMILIES_8(X)
#undef X
    Table& t = table(DEVICE);
    Older<DEVICE, D, d8::D3DRECT, d8::D3DLIGHT8>::put(t);
    t.wait<DEVICE, &D::SetIndices, &D::ApplyStateBlock, &D::CaptureStateBlock>();
    t.put<DEVICE, &D::SetStreamSource>(&setStream);
    t.put<DEVICE, &D::CreateVertexShader>(&createVertexShader);
    t.put<DEVICE, &D::SetVertexShader>(&setVertexShader);
    t.put<DEVICE, &D::DeleteVertexShader>(&deleteVertexShader);
    t.put<DEVICE, &D::CreatePixelShader>(&createPixelShader);
    t.put<DEVICE, &D::SetPixelShader>(&setPixelShader);
    t.put<DEVICE, &D::DeletePixelShader>(&deletePixelShader);
    t.put<DEVICE, &D::SetVertexShaderConstant>(&setNumbers<DEVICE, &D::SetVertexShaderConstant, 256, 16>);
    t.put<DEVICE, &D::SetPixelShaderConstant>(&setNumbers<DEVICE, &D::SetPixelShaderConstant, 224, 16>);
    table(Family::Flat8).wait<Family::Flat8, &d8::IDirect3DTexture8::UnlockRect>();
    table(Family::Cube8).wait<Family::Cube8, &d8::IDirect3DCubeTexture8::UnlockRect>();
    table(Family::Deep8).wait<Family::Deep8, &d8::IDirect3DVolumeTexture8::UnlockBox>();
    table(Family::Surface8).wait<Family::Surface8, &d8::IDirect3DSurface8::UnlockRect>();
    table(Family::Volume8).wait<Family::Volume8, &d8::IDirect3DVolume8::UnlockBox>();
    Written<Family::Vertices8, d8::IDirect3DVertexBuffer8>::put(table(Family::Vertices8));
    Written<Family::Indices8, d8::IDirect3DIndexBuffer8>::put(table(Family::Indices8));
    Private<Family::Vertices8, d8::IDirect3DVertexBuffer8>::put(table(Family::Vertices8));
    Private<Family::Indices8, d8::IDirect3DIndexBuffer8>::put(table(Family::Indices8));
    Private<Family::Flat8, d8::IDirect3DTexture8>::put(table(Family::Flat8));
    Private<Family::Cube8, d8::IDirect3DCubeTexture8>::put(table(Family::Cube8));
    Private<Family::Deep8, d8::IDirect3DVolumeTexture8>::put(table(Family::Deep8));
    Private<Family::Surface8, d8::IDirect3DSurface8>::put(table(Family::Surface8));
    Private<Family::Volume8, d8::IDirect3DVolume8>::put(table(Family::Volume8));
#define X(name, methods, waits) out[uint32_t(Family::name)] = table(Family::name);
    GD_FAMILIES_8(X)
#undef X
}

d8::IDirect3D8* create8() { return at<d8::IDirect3D8>(uint32_t(cross(CREATE_8, nullptr))); }

}  // namespace gd::split
