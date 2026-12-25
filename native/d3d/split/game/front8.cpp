// Direct3D 8 as a game sees it whose engine is on the other side.
#include "older.h"

namespace gd::split {
namespace {

using D = d8::IDirect3DDevice8;
constexpr Family DEVICE = Family::Device8;

HRESULT STDMETHODCALLTYPE setStream(Front* self, UINT index, d8::IDirect3DVertexBuffer8* buffer, UINT stride) {
    if (index >= 16) return D3DERR_INVALIDCALL;
    later<DEVICE, &D::SetStreamSource>(self, index, buffer, stride);
    return D3D_OK;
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
