// The engine's half: finds the object behind a front and the front of an object.
#pragma once
#include "../wire.h"

#include <initializer_list>

namespace gd::split {

// The front of [object], which gives away one reference to it. [family] is Count when it is not known.
uint32_t frontOf(IUnknown* object, Family family, Line* line);

template <class I>
constexpr Family FAMILY = Family::Count;
#define GD_IS(type, family) \
    template <>             \
    inline constexpr Family FAMILY<type> = Family::family;
GD_IS(ID3D11Device, Device11) GD_IS(ID3D11DeviceContext, Context11) GD_IS(ID3D11DeviceContext1, Context11) GD_IS(ID3D11DeviceContext2, Context11)
GD_IS(ID3D11DeviceContext3, Context11) GD_IS(ID3D11Buffer, Buffer11) GD_IS(ID3D11Texture1D, Line11) GD_IS(ID3D11Texture2D, Flat11)
GD_IS(ID3D11Texture2D1, Flat11) GD_IS(ID3D11Texture3D, Deep11) GD_IS(ID3D11Texture3D1, Deep11) GD_IS(ID3D11ShaderResourceView, Srv11)
GD_IS(ID3D11ShaderResourceView1, Srv11) GD_IS(ID3D11UnorderedAccessView, Uav11) GD_IS(ID3D11UnorderedAccessView1, Uav11) GD_IS(ID3D11RenderTargetView, Rtv11)
GD_IS(ID3D11RenderTargetView1, Rtv11) GD_IS(ID3D11DepthStencilView, Dsv11) GD_IS(ID3D11BlendState, Blend11) GD_IS(ID3D11BlendState1, Blend11)
GD_IS(ID3D11DepthStencilState, Depth11) GD_IS(ID3D11RasterizerState, Raster11) GD_IS(ID3D11RasterizerState1, Raster11) GD_IS(ID3D11RasterizerState2, Raster11)
GD_IS(ID3D11SamplerState, Sampler11) GD_IS(ID3D11InputLayout, Child11) GD_IS(ID3D11VertexShader, Child11) GD_IS(ID3D11PixelShader, Child11)
GD_IS(ID3D11GeometryShader, Child11) GD_IS(ID3D11HullShader, Child11) GD_IS(ID3D11DomainShader, Child11) GD_IS(ID3D11ComputeShader, Child11)
GD_IS(ID3DDeviceContextState, Child11) GD_IS(ID3D11Query, Query11) GD_IS(ID3D11Query1, Query11) GD_IS(ID3D11Predicate, Query11) GD_IS(ID3D11CommandList, List11)
GD_IS(ID3D11ClassLinkage, Linkage11) GD_IS(IDXGISurface, DxgiSurface11) GD_IS(IDXGISwapChain1, SwapChain11)
GD_IS(ID3D10Device, Device10) GD_IS(ID3D10Device1, Device10) GD_IS(ID3D10Buffer, Buffer10) GD_IS(ID3D10Texture1D, Line10)
GD_IS(ID3D10Texture2D, Flat10) GD_IS(ID3D10Texture3D, Deep10) GD_IS(ID3D10ShaderResourceView, Srv10) GD_IS(ID3D10ShaderResourceView1, Srv10)
GD_IS(ID3D10RenderTargetView, Rtv10) GD_IS(ID3D10DepthStencilView, Dsv10) GD_IS(ID3D10BlendState, Blend10) GD_IS(ID3D10BlendState1, Blend10)
GD_IS(ID3D10DepthStencilState, Depth10) GD_IS(ID3D10RasterizerState, Raster10) GD_IS(ID3D10SamplerState, Sampler10) GD_IS(ID3D10InputLayout, Child10)
GD_IS(ID3D10VertexShader, Child10) GD_IS(ID3D10GeometryShader, Child10) GD_IS(ID3D10PixelShader, Child10) GD_IS(ID3D10Query, Query10)
GD_IS(ID3D10Predicate, Query10)
GD_IS(IDirect3D9, Direct3D9) GD_IS(IDirect3DDevice9, Device9) GD_IS(IDirect3DDevice9Ex, Device9) GD_IS(IDirect3DSwapChain9, SwapChain9)
GD_IS(IDirect3DSurface9, Surface9) GD_IS(IDirect3DVolume9, Volume9) GD_IS(IDirect3DTexture9, Flat9) GD_IS(IDirect3DCubeTexture9, Cube9)
GD_IS(IDirect3DVolumeTexture9, Deep9) GD_IS(IDirect3DVertexBuffer9, Vertices9) GD_IS(IDirect3DIndexBuffer9, Indices9)
GD_IS(IDirect3DVertexDeclaration9, Declaration9) GD_IS(IDirect3DVertexShader9, VertexShader9) GD_IS(IDirect3DPixelShader9, PixelShader9)
GD_IS(IDirect3DStateBlock9, StateBlock9) GD_IS(IDirect3DQuery9, Query9)
GD_IS(d8::IDirect3D8, Direct3D8) GD_IS(d8::IDirect3DDevice8, Device8) GD_IS(d8::IDirect3DSwapChain8, SwapChain8) GD_IS(d8::IDirect3DSurface8, Surface8)
GD_IS(d8::IDirect3DVolume8, Volume8) GD_IS(d8::IDirect3DTexture8, Flat8) GD_IS(d8::IDirect3DCubeTexture8, Cube8) GD_IS(d8::IDirect3DVolumeTexture8, Deep8)
GD_IS(d8::IDirect3DVertexBuffer8, Vertices8) GD_IS(d8::IDirect3DIndexBuffer8, Indices8)
#undef GD_IS

template <class I>
uint32_t frontOf(I* object, Line* line) {
    return frontOf(static_cast<IUnknown*>(object), FAMILY<I>, line);
}

// Asks the game's half for something only it knows. 0 on a thread of the engine's own, which has no such half.
// What Windows has for calling into the game, null where it has nothing of the kind.
void* dispatcher();
uint32_t ask(Asked function, std::initializer_list<uint32_t> arguments);
void askThere(uint32_t question);

// Marks a thread as the engine's own.
void becomeOwn();
bool isOwn();

}  // namespace gd::split
