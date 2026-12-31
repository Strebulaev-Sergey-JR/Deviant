// Direct3D 9 as a game sees it whose engine is on the other side.
#include "older.h"

namespace gd::split {
namespace {

using D = IDirect3DDevice9Ex;
constexpr Family DEVICE = Family::Device9;

HRESULT STDMETHODCALLTYPE setStream(Front* self, UINT index, IDirect3DVertexBuffer9* buffer, UINT offset, UINT stride) {
    if (index >= 16) return D3DERR_INVALIDCALL;
    later<DEVICE, &D::SetStreamSource>(self, index, buffer, offset, stride);
    return D3D_OK;
}
HRESULT STDMETHODCALLTYPE setFrequency(Front* self, UINT index, UINT frequency) {
    if (index >= 16 || !frequency || (!index && (frequency & D3DSTREAMSOURCE_INSTANCEDATA))) return D3DERR_INVALIDCALL;
    later<DEVICE, &D::SetStreamSourceFreq>(self, index, frequency);
    return D3D_OK;
}
HRESULT STDMETHODCALLTYPE allThere(Front*, IDirect3DResource9**, UINT32) { return D3D_OK; }

Table tables[FAMILIES];

Table& table(Family f) { return tables[uint32_t(f)]; }

void fillDevice(Table& t) {
    Older<DEVICE, D, D3DRECT, D3DLIGHT9>::put(t);
    t.wait<DEVICE, &D::SetVertexShader, &D::SetPixelShader, &D::SetSamplerState, &D::SetVertexDeclaration, &D::SetFVF, &D::SetIndices>();
    t.put<DEVICE, &D::CheckResourceResidency>(&allThere);
    t.put<DEVICE, &D::SetScissorRect>(&Given<DEVICE, &D::SetScissorRect>::set);
    t.put<DEVICE, &D::SetStreamSource>(&setStream);
    t.put<DEVICE, &D::SetStreamSourceFreq>(&setFrequency);
    t.put<DEVICE, &D::SetVertexShaderConstantF>(&setNumbers<DEVICE, &D::SetVertexShaderConstantF, 256, 16>);
    t.put<DEVICE, &D::SetPixelShaderConstantF>(&setNumbers<DEVICE, &D::SetPixelShaderConstantF, 224, 16>);
    t.put<DEVICE, &D::SetVertexShaderConstantI>(&setNumbers<DEVICE, &D::SetVertexShaderConstantI, 16, 16>);
    t.put<DEVICE, &D::SetPixelShaderConstantI>(&setNumbers<DEVICE, &D::SetPixelShaderConstantI, 16, 16>);
    t.put<DEVICE, &D::SetVertexShaderConstantB>(&setNumbers<DEVICE, &D::SetVertexShaderConstantB, 16, 4>);
    t.put<DEVICE, &D::SetPixelShaderConstantB>(&setNumbers<DEVICE, &D::SetPixelShaderConstantB, 16, 4>);
}

}  // namespace

void fillTables(uint32_t (&out)[FAMILIES + 1]) {
#define X(name, methods, waits) table(Family::name).fill<Family::name>();
    GD_FAMILIES_9(X)
#undef X
    fillDevice(table(DEVICE));
    table(Family::Flat9).wait<Family::Flat9, &IDirect3DTexture9::UnlockRect>();
    table(Family::Cube9).wait<Family::Cube9, &IDirect3DCubeTexture9::UnlockRect>();
    table(Family::Deep9).wait<Family::Deep9, &IDirect3DVolumeTexture9::UnlockBox>();
    table(Family::Surface9).wait<Family::Surface9, &IDirect3DSurface9::UnlockRect>();
    table(Family::Volume9).wait<Family::Volume9, &IDirect3DVolume9::UnlockBox>();
    table(Family::StateBlock9).wait<Family::StateBlock9, &IDirect3DStateBlock9::Capture, &IDirect3DStateBlock9::Apply>();
    table(Family::Query9).wait<Family::Query9, &IDirect3DQuery9::Issue>();
    Written<Family::Vertices9, IDirect3DVertexBuffer9>::put(table(Family::Vertices9));
    Written<Family::Indices9, IDirect3DIndexBuffer9>::put(table(Family::Indices9));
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
