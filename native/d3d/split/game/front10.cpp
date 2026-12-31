// Direct3D 10 as a game sees it whose engine is on the other side. The device takes the commands itself,
// so it has a line as the context of 11 has one.
#include "kept.h"

#include "../../src/device.h"

namespace gd::split {
namespace {

using D = ID3D10Device1;
constexpr Family DEVICE = Family::Device10;

template <auto M, class... A>
void wait(Front* self, A... a) {
    later<DEVICE, M>(self, a...);
}
template <class T>
Data several(const T* from, UINT count) {
    return {from, uint32_t(count * sizeof(T))};
}
// More than there are places for would only be passed over.
constexpr UINT MOST = 128;

template <auto M, class T>
void STDMETHODCALLTYPE setObjects(Front* self, UINT start, UINT count, T* const* objects) {
    if (count <= MOST) wait<M>(self, start, count, several(objects, count));
}
void STDMETHODCALLTYPE setVertices(Front* self, UINT start, UINT count, ID3D10Buffer* const* buffers, const UINT* strides, const UINT* offsets) {
    if (count <= MOST) wait<&D::IASetVertexBuffers>(self, start, count, several(buffers, count), several(strides, count), several(offsets, count));
}
void STDMETHODCALLTYPE setStreams(Front* self, UINT count, ID3D10Buffer* const* buffers, const UINT* offsets) {
    if (count <= MOST) wait<&D::SOSetTargets>(self, count, several(buffers, count), several(offsets, count));
}
void STDMETHODCALLTYPE setTargets(Front* self, UINT count, ID3D10RenderTargetView* const* colors, ID3D10DepthStencilView* depth) {
    if (count <= MOST) wait<&D::OMSetRenderTargets>(self, count, several(colors, count), depth);
}
void STDMETHODCALLTYPE setBlend(Front* self, ID3D10BlendState* state, const FLOAT factor[4], UINT mask) {
    wait<&D::OMSetBlendState>(self, state, several(factor, 4), mask);
}
void STDMETHODCALLTYPE setViewports(Front* self, UINT count, const D3D10_VIEWPORT* v) {
    if (count <= MOST) wait<&D::RSSetViewports>(self, count, several(v, count));
}
void STDMETHODCALLTYPE setScissors(Front* self, UINT count, const D3D10_RECT* r) {
    if (count <= MOST) wait<&D::RSSetScissorRects>(self, count, several(r, count));
}
void STDMETHODCALLTYPE clearTarget(Front* self, ID3D10RenderTargetView* view, const FLOAT color[4]) {
    wait<&D::ClearRenderTargetView>(self, view, several(color, 4));
}
void STDMETHODCALLTYPE copyRegion(Front* self, ID3D10Resource* to, UINT part, UINT x, UINT y, UINT z, ID3D10Resource* from, UINT which, const D3D10_BOX* box) {
    wait<&D::CopySubresourceRegion>(self, to, part, x, y, z, from, which, several(box, 1));
}
// How much there is to read is only known for a buffer.
void STDMETHODCALLTYPE update(Front* self, ID3D10Resource* resource, UINT part, const D3D10_BOX* box, const void* data, UINT row, UINT slice) {
    const Front* b = reinterpret_cast<Front*>(resource);
    const bool buffer = b && b->family == uint32_t(Family::Buffer10);
    const UINT bytes = !buffer || part || (box && box->left >= box->right) ? ~0u : box ? box->right - box->left : b->size;
    if (!data || bytes > MOST_BYTES) now<DEVICE, &D::UpdateSubresource>(self, resource, part, box, data, row, slice);
    else wait<&D::UpdateSubresource>(self, resource, part, several(box, 1), Data{data, bytes}, row, slice);
}

void fillDevice(Table& t) {
#define X(S)                                                                                                             \
    t.put<DEVICE, &D::S##SetConstantBuffers>(&setObjects<&D::S##SetConstantBuffers, ID3D10Buffer>);                     \
    t.put<DEVICE, &D::S##SetShaderResources>(&setObjects<&D::S##SetShaderResources, ID3D10ShaderResourceView>);         \
    t.put<DEVICE, &D::S##SetSamplers>(&setObjects<&D::S##SetSamplers, ID3D10SamplerState>);
    X(VS)
    X(PS)
    X(GS)
#undef X
    t.wait<DEVICE, &D::VSSetShader, &D::PSSetShader, &D::GSSetShader, &D::DrawIndexed, &D::Draw, &D::DrawIndexedInstanced, &D::DrawInstanced, &D::DrawAuto,
           &D::IASetInputLayout, &D::IASetIndexBuffer, &D::IASetPrimitiveTopology, &D::SetPredication, &D::OMSetDepthStencilState, &D::RSSetState,
           &D::CopyResource, &D::ClearDepthStencilView, &D::GenerateMips, &D::ResolveSubresource, &D::ClearState>();
    t.put<DEVICE, &D::IASetVertexBuffers>(&setVertices);
    t.put<DEVICE, &D::SOSetTargets>(&setStreams);
    t.put<DEVICE, &D::OMSetRenderTargets>(&setTargets);
    t.put<DEVICE, &D::OMSetBlendState>(&setBlend);
    t.put<DEVICE, &D::RSSetViewports>(&setViewports);
    t.put<DEVICE, &D::RSSetScissorRects>(&setScissors);
    t.put<DEVICE, &D::ClearRenderTargetView>(&clearTarget);
    t.put<DEVICE, &D::CopySubresourceRegion>(&copyRegion);
    t.put<DEVICE, &D::UpdateSubresource>(&update);
}

Table tables[FAMILIES];

Table& table(Family f) { return tables[uint32_t(f)]; }

template <Family... F>
void keepObjects() {
    (Private<F, ID3D10DeviceChild>::put(table(F)), ...);
}

}  // namespace

void fillTables10(uint32_t (&out)[FAMILIES + 1]) {
#define X(name, methods, waits) table(Family::name).fill<Family::name>();
    GD_FAMILIES_10(X)
#undef X
    fillDevice(table(DEVICE));
    Private<DEVICE, ID3D10Device>::put(table(DEVICE));
    keepObjects<Family::Buffer10, Family::Line10, Family::Flat10, Family::Deep10, Family::Srv10, Family::Rtv10, Family::Dsv10, Family::Blend10, Family::Depth10,
                Family::Raster10, Family::Sampler10, Family::Child10, Family::Query10>();
#define X(name, methods, waits) out[uint32_t(Family::name)] = table(Family::name);
    GD_FAMILIES_10(X)
#undef X
}

HRESULT createDevice10(IDXGIAdapter* adapter, UINT flags, D3D_FEATURE_LEVEL level, ID3D10Device** out) {
    if (out) *out = nullptr;
    Com<IDXGIAdapter> chosen = adapter;
    if (!chosen) chosen = firstAdapter();
    if (!chosen) return DXGI_ERROR_UNSUPPORTED;
    const uint32_t words[] = {flags, uint32_t(level), addressOf(out)};
    const HRESULT hr = HRESULT(cross(CREATE_10, words));
    // For as long as anything of the device is left, which only the engine knows.
    if (SUCCEEDED(hr) && out && *out) at<Line>(reinterpret_cast<Front*>(*out)->line)->adapter = addressOf(chosen.take());
    return hr;
}

}  // namespace gd::split
