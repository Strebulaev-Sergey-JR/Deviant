// Every method of every object a 32-bit game can come to have, in the order in which it finds them in
// memory. Both halves count them alike, so a number says which one a call is for.
#pragma once
#include "../src/vk.h"

#include <d3d9.h>

#include <d3d10_1.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>

#include "../src/swapmaker.h"
#include "../src8/api8.h"

#include <cstddef>
#include <cstdint>

namespace gd::split {

template <auto... M>
struct Methods {
    static constexpr uint32_t COUNT = sizeof...(M);
};

template <class A, auto... M>
struct WithMore;
template <auto... A, auto... M>
struct WithMore<Methods<A...>, M...> {
    using Type = Methods<A..., M...>;
};
template <class A, auto... M>
using With = typename WithMore<A, M...>::Type;

// The headers have a second QueryInterface that is only there for the compiler.
inline constexpr HRESULT (STDMETHODCALLTYPE IUnknown::*ASK)(REFIID, void**) = &IUnknown::QueryInterface;
inline constexpr ULONG (STDMETHODCALLTYPE IUnknown::*HOLD)() = &IUnknown::AddRef;
inline constexpr ULONG (STDMETHODCALLTYPE IUnknown::*LET_GO)() = &IUnknown::Release;
using Unknown = Methods<ASK, HOLD, LET_GO>;

// Whether a method takes a number of 64 bits, which is two words of a 32-bit game. For a processor of 64
// bits a size looks the same, so these are named. Others that do are of parts the engine does not have.
template <auto M>
constexpr bool WIDE = false;
template <>
inline constexpr bool WIDE<&IDXGIKeyedMutex::AcquireSync> = true;
template <>
inline constexpr bool WIDE<&IDXGIKeyedMutex::ReleaseSync> = true;
template <>
inline constexpr bool WIDE<&ID3D11Device5::CreateFence> = true;
template <>
inline constexpr bool WIDE<&ID3D11DeviceContext4::Signal> = true;
template <>
inline constexpr bool WIDE<&ID3D11DeviceContext4::Wait> = true;
template <>
inline constexpr bool WIDE<&ID3D11Fence::SetEventOnCompletion> = true;

// ================ Direct3D 11 ================

using DeviceChild11 = With<Unknown, &ID3D11DeviceChild::GetDevice, &ID3D11DeviceChild::GetPrivateData, &ID3D11DeviceChild::SetPrivateData,
                           &ID3D11DeviceChild::SetPrivateDataInterface>;
using Resource11 = With<DeviceChild11, &ID3D11Resource::GetType, &ID3D11Resource::SetEvictionPriority, &ID3D11Resource::GetEvictionPriority>;
using View11 = With<DeviceChild11, &ID3D11View::GetResource>;

using Device11Methods =
    With<Unknown,
#define M(name) &ID3D11Device::name
         M(CreateBuffer), M(CreateTexture1D), M(CreateTexture2D), M(CreateTexture3D), M(CreateShaderResourceView), M(CreateUnorderedAccessView),
         M(CreateRenderTargetView), M(CreateDepthStencilView), M(CreateInputLayout), M(CreateVertexShader), M(CreateGeometryShader),
         M(CreateGeometryShaderWithStreamOutput), M(CreatePixelShader), M(CreateHullShader), M(CreateDomainShader), M(CreateComputeShader), M(CreateClassLinkage),
         M(CreateBlendState), M(CreateDepthStencilState), M(CreateRasterizerState), M(CreateSamplerState), M(CreateQuery), M(CreatePredicate), M(CreateCounter),
         M(CreateDeferredContext), M(OpenSharedResource), M(CheckFormatSupport), M(CheckMultisampleQualityLevels), M(CheckCounterInfo), M(CheckCounter),
         M(CheckFeatureSupport), M(GetPrivateData), M(SetPrivateData), M(SetPrivateDataInterface), M(GetFeatureLevel), M(GetCreationFlags),
         M(GetDeviceRemovedReason), M(GetImmediateContext), M(SetExceptionMode), M(GetExceptionMode),
#undef M
         &ID3D11Device1::GetImmediateContext1, &ID3D11Device1::CreateDeferredContext1, &ID3D11Device1::CreateBlendState1, &ID3D11Device1::CreateRasterizerState1,
         &ID3D11Device1::CreateDeviceContextState, &ID3D11Device1::OpenSharedResource1, &ID3D11Device1::OpenSharedResourceByName,
         &ID3D11Device2::GetImmediateContext2, &ID3D11Device2::CreateDeferredContext2, &ID3D11Device2::GetResourceTiling,
         &ID3D11Device2::CheckMultisampleQualityLevels1,
         &ID3D11Device3::CreateTexture2D1, &ID3D11Device3::CreateTexture3D1, &ID3D11Device3::CreateRasterizerState2, &ID3D11Device3::CreateShaderResourceView1,
         &ID3D11Device3::CreateUnorderedAccessView1, &ID3D11Device3::CreateRenderTargetView1, &ID3D11Device3::CreateQuery1, &ID3D11Device3::GetImmediateContext3,
         &ID3D11Device3::CreateDeferredContext3, &ID3D11Device3::WriteToSubresource, &ID3D11Device3::ReadFromSubresource,
         &ID3D11Device4::RegisterDeviceRemovedEvent, &ID3D11Device4::UnregisterDeviceRemoved,
         &ID3D11Device5::OpenSharedFence, &ID3D11Device5::CreateFence>;

using Context11Methods =
    With<DeviceChild11,
#define M(name) &ID3D11DeviceContext::name
         M(VSSetConstantBuffers), M(PSSetShaderResources), M(PSSetShader), M(PSSetSamplers), M(VSSetShader), M(DrawIndexed), M(Draw), M(Map), M(Unmap),
         M(PSSetConstantBuffers), M(IASetInputLayout), M(IASetVertexBuffers), M(IASetIndexBuffer), M(DrawIndexedInstanced), M(DrawInstanced),
         M(GSSetConstantBuffers), M(GSSetShader), M(IASetPrimitiveTopology), M(VSSetShaderResources), M(VSSetSamplers), M(Begin), M(End), M(GetData),
         M(SetPredication), M(GSSetShaderResources), M(GSSetSamplers), M(OMSetRenderTargets), M(OMSetRenderTargetsAndUnorderedAccessViews), M(OMSetBlendState),
         M(OMSetDepthStencilState), M(SOSetTargets), M(DrawAuto), M(DrawIndexedInstancedIndirect), M(DrawInstancedIndirect), M(Dispatch), M(DispatchIndirect),
         M(RSSetState), M(RSSetViewports), M(RSSetScissorRects), M(CopySubresourceRegion), M(CopyResource), M(UpdateSubresource), M(CopyStructureCount),
         M(ClearRenderTargetView), M(ClearUnorderedAccessViewUint), M(ClearUnorderedAccessViewFloat), M(ClearDepthStencilView), M(GenerateMips),
         M(SetResourceMinLOD), M(GetResourceMinLOD), M(ResolveSubresource), M(ExecuteCommandList), M(HSSetShaderResources), M(HSSetShader), M(HSSetSamplers),
         M(HSSetConstantBuffers), M(DSSetShaderResources), M(DSSetShader), M(DSSetSamplers), M(DSSetConstantBuffers), M(CSSetShaderResources),
         M(CSSetUnorderedAccessViews), M(CSSetShader), M(CSSetSamplers), M(CSSetConstantBuffers), M(VSGetConstantBuffers), M(PSGetShaderResources),
         M(PSGetShader), M(PSGetSamplers), M(VSGetShader), M(PSGetConstantBuffers), M(IAGetInputLayout), M(IAGetVertexBuffers), M(IAGetIndexBuffer),
         M(GSGetConstantBuffers), M(GSGetShader), M(IAGetPrimitiveTopology), M(VSGetShaderResources), M(VSGetSamplers), M(GetPredication),
         M(GSGetShaderResources), M(GSGetSamplers), M(OMGetRenderTargets), M(OMGetRenderTargetsAndUnorderedAccessViews), M(OMGetBlendState),
         M(OMGetDepthStencilState), M(SOGetTargets), M(RSGetState), M(RSGetViewports), M(RSGetScissorRects), M(HSGetShaderResources), M(HSGetShader),
         M(HSGetSamplers), M(HSGetConstantBuffers), M(DSGetShaderResources), M(DSGetShader), M(DSGetSamplers), M(DSGetConstantBuffers), M(CSGetShaderResources),
         M(CSGetUnorderedAccessViews), M(CSGetShader), M(CSGetSamplers), M(CSGetConstantBuffers), M(ClearState), M(Flush), M(GetType), M(GetContextFlags),
         M(FinishCommandList),
#undef M
#define M(name) &ID3D11DeviceContext1::name
         M(CopySubresourceRegion1), M(UpdateSubresource1), M(DiscardResource), M(DiscardView), M(VSSetConstantBuffers1), M(HSSetConstantBuffers1),
         M(DSSetConstantBuffers1), M(GSSetConstantBuffers1), M(PSSetConstantBuffers1), M(CSSetConstantBuffers1), M(VSGetConstantBuffers1),
         M(HSGetConstantBuffers1), M(DSGetConstantBuffers1), M(GSGetConstantBuffers1), M(PSGetConstantBuffers1), M(CSGetConstantBuffers1),
         M(SwapDeviceContextState), M(ClearView), M(DiscardView1),
#undef M
#define M(name) &ID3D11DeviceContext2::name
         M(UpdateTileMappings), M(CopyTileMappings), M(CopyTiles), M(UpdateTiles), M(ResizeTilePool), M(TiledResourceBarrier), M(IsAnnotationEnabled),
         M(SetMarkerInt), M(BeginEventInt), M(EndEvent),
#undef M
         &ID3D11DeviceContext3::Flush1, &ID3D11DeviceContext3::SetHardwareProtectionState, &ID3D11DeviceContext3::GetHardwareProtectionState,
         &ID3D11DeviceContext4::Signal, &ID3D11DeviceContext4::Wait>;

using Annotation11Methods = With<Unknown, &ID3DUserDefinedAnnotation::BeginEvent, &ID3DUserDefinedAnnotation::EndEvent, &ID3DUserDefinedAnnotation::SetMarker,
                                 &ID3DUserDefinedAnnotation::GetStatus>;
using Multithread11Methods = With<Unknown, &ID3D11Multithread::Enter, &ID3D11Multithread::Leave, &ID3D11Multithread::SetMultithreadProtected,
                                  &ID3D11Multithread::GetMultithreadProtected>;
using Maker11Methods = With<Unknown, &ISwapChainMaker::MakeSwapChain>;

using Buffer11Methods = With<Resource11, &ID3D11Buffer::GetDesc>;
using Line11Methods = With<Resource11, &ID3D11Texture1D::GetDesc>;
using Flat11Methods = With<Resource11, &ID3D11Texture2D::GetDesc, &ID3D11Texture2D1::GetDesc1>;
using Deep11Methods = With<Resource11, &ID3D11Texture3D::GetDesc, &ID3D11Texture3D1::GetDesc1>;
using Srv11Methods = With<View11, &ID3D11ShaderResourceView::GetDesc, &ID3D11ShaderResourceView1::GetDesc1>;
using Uav11Methods = With<View11, &ID3D11UnorderedAccessView::GetDesc, &ID3D11UnorderedAccessView1::GetDesc1>;
using Rtv11Methods = With<View11, &ID3D11RenderTargetView::GetDesc, &ID3D11RenderTargetView1::GetDesc1>;
using Dsv11Methods = With<View11, &ID3D11DepthStencilView::GetDesc>;
using Blend11Methods = With<DeviceChild11, &ID3D11BlendState::GetDesc, &ID3D11BlendState1::GetDesc1>;
using Depth11Methods = With<DeviceChild11, &ID3D11DepthStencilState::GetDesc>;
using Raster11Methods = With<DeviceChild11, &ID3D11RasterizerState::GetDesc, &ID3D11RasterizerState1::GetDesc1, &ID3D11RasterizerState2::GetDesc2>;
using Sampler11Methods = With<DeviceChild11, &ID3D11SamplerState::GetDesc>;
using Query11Methods = With<DeviceChild11, &ID3D11Asynchronous::GetDataSize, &ID3D11Query::GetDesc, &ID3D11Query1::GetDesc1>;
using List11Methods = With<DeviceChild11, &ID3D11CommandList::GetContextFlags>;
using Linkage11Methods = With<DeviceChild11, &ID3D11ClassLinkage::GetClassInstance, &ID3D11ClassLinkage::CreateClassInstance>;

using Fence11Methods = With<DeviceChild11, &ID3D11Fence::CreateSharedHandle, &ID3D11Fence::GetCompletedValue, &ID3D11Fence::SetEventOnCompletion>;

using DxgiObject = With<Unknown, &IDXGIObject::SetPrivateData, &IDXGIObject::SetPrivateDataInterface, &IDXGIObject::GetPrivateData, &IDXGIObject::GetParent>;
using DxgiChild = With<DxgiObject, &IDXGIDeviceSubObject::GetDevice>;
using DxgiDevice11Methods =
    With<DxgiObject, &IDXGIDevice::GetAdapter, &IDXGIDevice::CreateSurface, &IDXGIDevice::QueryResourceResidency, &IDXGIDevice::SetGPUThreadPriority,
         &IDXGIDevice::GetGPUThreadPriority, &IDXGIDevice1::SetMaximumFrameLatency, &IDXGIDevice1::GetMaximumFrameLatency, &IDXGIDevice2::OfferResources,
         &IDXGIDevice2::ReclaimResources, &IDXGIDevice2::EnqueueSetEvent, &IDXGIDevice3::Trim, &IDXGIDevice4::OfferResources1, &IDXGIDevice4::ReclaimResources1>;
using DxgiResource11Methods = With<DxgiChild, &IDXGIResource::GetSharedHandle, &IDXGIResource::GetUsage, &IDXGIResource::SetEvictionPriority,
                                   &IDXGIResource::GetEvictionPriority, &IDXGIResource1::CreateSubresourceSurface, &IDXGIResource1::CreateSharedHandle>;
using DxgiSurface11Methods = With<DxgiChild, &IDXGISurface::GetDesc, &IDXGISurface::Map, &IDXGISurface::Unmap, &IDXGISurface1::GetDC, &IDXGISurface1::ReleaseDC,
                                  &IDXGISurface2::GetResource>;
using KeyedMutex11Methods = With<DxgiChild, &IDXGIKeyedMutex::AcquireSync, &IDXGIKeyedMutex::ReleaseSync>;
using SwapChain11Methods =
    With<DxgiChild,
#define M(name) &IDXGISwapChain::name
         M(Present), M(GetBuffer), M(SetFullscreenState), M(GetFullscreenState), M(GetDesc), M(ResizeBuffers), M(ResizeTarget), M(GetContainingOutput),
         M(GetFrameStatistics), M(GetLastPresentCount),
#undef M
#define M(name) &IDXGISwapChain1::name
         M(GetDesc1), M(GetFullscreenDesc), M(GetHwnd), M(GetCoreWindow), M(Present1), M(IsTemporaryMonoSupported), M(GetRestrictToOutput), M(SetBackgroundColor),
         M(GetBackgroundColor), M(SetRotation), M(GetRotation),
#undef M
#define M(name) &IDXGISwapChain2::name
         M(SetSourceSize), M(GetSourceSize), M(SetMaximumFrameLatency), M(GetMaximumFrameLatency), M(GetFrameLatencyWaitableObject), M(SetMatrixTransform),
         M(GetMatrixTransform),
#undef M
         &IDXGISwapChain3::GetCurrentBackBufferIndex, &IDXGISwapChain3::CheckColorSpaceSupport, &IDXGISwapChain3::SetColorSpace1, &IDXGISwapChain3::ResizeBuffers1,
         &IDXGISwapChain4::SetHDRMetaData>;

// ================ Direct3D 10 ================

using DeviceChild10 = With<Unknown, &ID3D10DeviceChild::GetDevice, &ID3D10DeviceChild::GetPrivateData, &ID3D10DeviceChild::SetPrivateData,
                           &ID3D10DeviceChild::SetPrivateDataInterface>;
using Resource10 = With<DeviceChild10, &ID3D10Resource::GetType, &ID3D10Resource::SetEvictionPriority, &ID3D10Resource::GetEvictionPriority>;
using View10 = With<DeviceChild10, &ID3D10View::GetResource>;
using Async10 = With<DeviceChild10, &ID3D10Asynchronous::Begin, &ID3D10Asynchronous::End, &ID3D10Asynchronous::GetData, &ID3D10Asynchronous::GetDataSize>;

using Device10Methods =
    With<Unknown,
#define M(name) &ID3D10Device::name
         M(VSSetConstantBuffers), M(PSSetShaderResources), M(PSSetShader), M(PSSetSamplers), M(VSSetShader), M(DrawIndexed), M(Draw), M(PSSetConstantBuffers),
         M(IASetInputLayout), M(IASetVertexBuffers), M(IASetIndexBuffer), M(DrawIndexedInstanced), M(DrawInstanced), M(GSSetConstantBuffers), M(GSSetShader),
         M(IASetPrimitiveTopology), M(VSSetShaderResources), M(VSSetSamplers), M(SetPredication), M(GSSetShaderResources), M(GSSetSamplers),
         M(OMSetRenderTargets), M(OMSetBlendState), M(OMSetDepthStencilState), M(SOSetTargets), M(DrawAuto), M(RSSetState), M(RSSetViewports),
         M(RSSetScissorRects), M(CopySubresourceRegion), M(CopyResource), M(UpdateSubresource), M(ClearRenderTargetView), M(ClearDepthStencilView),
         M(GenerateMips), M(ResolveSubresource), M(VSGetConstantBuffers), M(PSGetShaderResources), M(PSGetShader), M(PSGetSamplers), M(VSGetShader),
         M(PSGetConstantBuffers), M(IAGetInputLayout), M(IAGetVertexBuffers), M(IAGetIndexBuffer), M(GSGetConstantBuffers), M(GSGetShader),
         M(IAGetPrimitiveTopology), M(VSGetShaderResources), M(VSGetSamplers), M(GetPredication), M(GSGetShaderResources), M(GSGetSamplers),
         M(OMGetRenderTargets), M(OMGetBlendState), M(OMGetDepthStencilState), M(SOGetTargets), M(RSGetState), M(RSGetViewports), M(RSGetScissorRects),
         M(GetDeviceRemovedReason), M(SetExceptionMode), M(GetExceptionMode), M(GetPrivateData), M(SetPrivateData), M(SetPrivateDataInterface), M(ClearState),
         M(Flush), M(CreateBuffer), M(CreateTexture1D), M(CreateTexture2D), M(CreateTexture3D), M(CreateShaderResourceView), M(CreateRenderTargetView),
         M(CreateDepthStencilView), M(CreateInputLayout), M(CreateVertexShader), M(CreateGeometryShader), M(CreateGeometryShaderWithStreamOutput),
         M(CreatePixelShader), M(CreateBlendState), M(CreateDepthStencilState), M(CreateRasterizerState), M(CreateSamplerState), M(CreateQuery),
         M(CreatePredicate), M(CreateCounter), M(CheckFormatSupport), M(CheckMultisampleQualityLevels), M(CheckCounterInfo), M(CheckCounter),
         M(GetCreationFlags), M(OpenSharedResource), M(SetTextFilterSize), M(GetTextFilterSize),
#undef M
         &ID3D10Device1::CreateShaderResourceView1, &ID3D10Device1::CreateBlendState1, &ID3D10Device1::GetFeatureLevel>;

using Buffer10Methods = With<Resource10, &ID3D10Buffer::Map, &ID3D10Buffer::Unmap, &ID3D10Buffer::GetDesc>;
using Line10Methods = With<Resource10, &ID3D10Texture1D::Map, &ID3D10Texture1D::Unmap, &ID3D10Texture1D::GetDesc>;
using Flat10Methods = With<Resource10, &ID3D10Texture2D::Map, &ID3D10Texture2D::Unmap, &ID3D10Texture2D::GetDesc>;
using Deep10Methods = With<Resource10, &ID3D10Texture3D::Map, &ID3D10Texture3D::Unmap, &ID3D10Texture3D::GetDesc>;
using Srv10Methods = With<View10, &ID3D10ShaderResourceView::GetDesc, &ID3D10ShaderResourceView1::GetDesc1>;
using Rtv10Methods = With<View10, &ID3D10RenderTargetView::GetDesc>;
using Dsv10Methods = With<View10, &ID3D10DepthStencilView::GetDesc>;
using Blend10Methods = With<DeviceChild10, &ID3D10BlendState::GetDesc, &ID3D10BlendState1::GetDesc1>;
using Depth10Methods = With<DeviceChild10, &ID3D10DepthStencilState::GetDesc>;
using Raster10Methods = With<DeviceChild10, &ID3D10RasterizerState::GetDesc>;
using Sampler10Methods = With<DeviceChild10, &ID3D10SamplerState::GetDesc>;
using Query10Methods = With<Async10, &ID3D10Query::GetDesc>;

// ================ Direct3D 9 ================

template <class T>
using Child9 = With<Unknown, &T::GetDevice>;
template <class T>
using Resource9Methods = With<Child9<T>, &T::SetPrivateData, &T::GetPrivateData, &T::FreePrivateData, &T::SetPriority, &T::GetPriority, &T::PreLoad, &T::GetType>;
template <class T>
using Texture9Methods = With<Resource9Methods<T>, &T::SetLOD, &T::GetLOD, &T::GetLevelCount, &T::SetAutoGenFilterType, &T::GetAutoGenFilterType, &T::GenerateMipSubLevels>;

using Direct3D9Methods =
    With<Unknown,
#define M(name) &IDirect3D9Ex::name
         M(RegisterSoftwareDevice), M(GetAdapterCount), M(GetAdapterIdentifier), M(GetAdapterModeCount), M(EnumAdapterModes), M(GetAdapterDisplayMode),
         M(CheckDeviceType), M(CheckDeviceFormat), M(CheckDeviceMultiSampleType), M(CheckDepthStencilMatch), M(CheckDeviceFormatConversion), M(GetDeviceCaps),
         M(GetAdapterMonitor), M(CreateDevice), M(GetAdapterModeCountEx), M(EnumAdapterModesEx), M(GetAdapterDisplayModeEx), M(CreateDeviceEx), M(GetAdapterLUID)>;
#undef M

using Device9Methods =
    With<Unknown,
#define M(name) &IDirect3DDevice9Ex::name
         M(TestCooperativeLevel), M(GetAvailableTextureMem), M(EvictManagedResources), M(GetDirect3D), M(GetDeviceCaps), M(GetDisplayMode),
         M(GetCreationParameters), M(SetCursorProperties), M(SetCursorPosition), M(ShowCursor), M(CreateAdditionalSwapChain), M(GetSwapChain),
         M(GetNumberOfSwapChains), M(Reset), M(Present), M(GetBackBuffer), M(GetRasterStatus), M(SetDialogBoxMode), M(SetGammaRamp), M(GetGammaRamp),
         M(CreateTexture), M(CreateVolumeTexture), M(CreateCubeTexture), M(CreateVertexBuffer), M(CreateIndexBuffer), M(CreateRenderTarget),
         M(CreateDepthStencilSurface), M(UpdateSurface), M(UpdateTexture), M(GetRenderTargetData), M(GetFrontBufferData), M(StretchRect), M(ColorFill),
         M(CreateOffscreenPlainSurface), M(SetRenderTarget), M(GetRenderTarget), M(SetDepthStencilSurface), M(GetDepthStencilSurface), M(BeginScene), M(EndScene),
         M(Clear), M(SetTransform), M(GetTransform), M(MultiplyTransform), M(SetViewport), M(GetViewport), M(SetMaterial), M(GetMaterial), M(SetLight),
         M(GetLight), M(LightEnable), M(GetLightEnable), M(SetClipPlane), M(GetClipPlane), M(SetRenderState), M(GetRenderState), M(CreateStateBlock),
         M(BeginStateBlock), M(EndStateBlock), M(SetClipStatus), M(GetClipStatus), M(GetTexture), M(SetTexture), M(GetTextureStageState),
         M(SetTextureStageState), M(GetSamplerState), M(SetSamplerState), M(ValidateDevice), M(SetPaletteEntries), M(GetPaletteEntries),
         M(SetCurrentTexturePalette), M(GetCurrentTexturePalette), M(SetScissorRect), M(GetScissorRect), M(SetSoftwareVertexProcessing),
         M(GetSoftwareVertexProcessing), M(SetNPatchMode), M(GetNPatchMode), M(DrawPrimitive), M(DrawIndexedPrimitive), M(DrawPrimitiveUP),
         M(DrawIndexedPrimitiveUP), M(ProcessVertices), M(CreateVertexDeclaration), M(SetVertexDeclaration), M(GetVertexDeclaration), M(SetFVF), M(GetFVF),
         M(CreateVertexShader), M(SetVertexShader), M(GetVertexShader), M(SetVertexShaderConstantF), M(GetVertexShaderConstantF), M(SetVertexShaderConstantI),
         M(GetVertexShaderConstantI), M(SetVertexShaderConstantB), M(GetVertexShaderConstantB), M(SetStreamSource), M(GetStreamSource), M(SetStreamSourceFreq),
         M(GetStreamSourceFreq), M(SetIndices), M(GetIndices), M(CreatePixelShader), M(SetPixelShader), M(GetPixelShader), M(SetPixelShaderConstantF),
         M(GetPixelShaderConstantF), M(SetPixelShaderConstantI), M(GetPixelShaderConstantI), M(SetPixelShaderConstantB), M(GetPixelShaderConstantB),
         M(DrawRectPatch), M(DrawTriPatch), M(DeletePatch), M(CreateQuery), M(SetConvolutionMonoKernel), M(ComposeRects), M(PresentEx), M(GetGPUThreadPriority),
         M(SetGPUThreadPriority), M(WaitForVBlank), M(CheckResourceResidency), M(SetMaximumFrameLatency), M(GetMaximumFrameLatency), M(CheckDeviceState),
         M(CreateRenderTargetEx), M(CreateOffscreenPlainSurfaceEx), M(CreateDepthStencilSurfaceEx), M(ResetEx), M(GetDisplayModeEx)>;
#undef M

using SwapChain9Methods =
    With<Unknown,
#define M(name) &IDirect3DSwapChain9Ex::name
         M(Present), M(GetFrontBufferData), M(GetBackBuffer), M(GetRasterStatus), M(GetDisplayMode), M(GetDevice), M(GetPresentParameters),
         M(GetLastPresentCount), M(GetPresentStats), M(GetDisplayModeEx)>;
#undef M
using Surface9Methods = With<Resource9Methods<IDirect3DSurface9>, &IDirect3DSurface9::GetContainer, &IDirect3DSurface9::GetDesc, &IDirect3DSurface9::LockRect,
                             &IDirect3DSurface9::UnlockRect, &IDirect3DSurface9::GetDC, &IDirect3DSurface9::ReleaseDC>;
using Volume9Methods = With<Child9<IDirect3DVolume9>, &IDirect3DVolume9::SetPrivateData, &IDirect3DVolume9::GetPrivateData, &IDirect3DVolume9::FreePrivateData,
                            &IDirect3DVolume9::GetContainer, &IDirect3DVolume9::GetDesc, &IDirect3DVolume9::LockBox, &IDirect3DVolume9::UnlockBox>;
using Flat9Methods = With<Texture9Methods<IDirect3DTexture9>, &IDirect3DTexture9::GetLevelDesc, &IDirect3DTexture9::GetSurfaceLevel, &IDirect3DTexture9::LockRect,
                          &IDirect3DTexture9::UnlockRect, &IDirect3DTexture9::AddDirtyRect>;
using Cube9Methods = With<Texture9Methods<IDirect3DCubeTexture9>, &IDirect3DCubeTexture9::GetLevelDesc, &IDirect3DCubeTexture9::GetCubeMapSurface,
                          &IDirect3DCubeTexture9::LockRect, &IDirect3DCubeTexture9::UnlockRect, &IDirect3DCubeTexture9::AddDirtyRect>;
using Deep9Methods = With<Texture9Methods<IDirect3DVolumeTexture9>, &IDirect3DVolumeTexture9::GetLevelDesc, &IDirect3DVolumeTexture9::GetVolumeLevel,
                          &IDirect3DVolumeTexture9::LockBox, &IDirect3DVolumeTexture9::UnlockBox, &IDirect3DVolumeTexture9::AddDirtyBox>;
using Vertices9Methods = With<Resource9Methods<IDirect3DVertexBuffer9>, &IDirect3DVertexBuffer9::Lock, &IDirect3DVertexBuffer9::Unlock, &IDirect3DVertexBuffer9::GetDesc>;
using Indices9Methods = With<Resource9Methods<IDirect3DIndexBuffer9>, &IDirect3DIndexBuffer9::Lock, &IDirect3DIndexBuffer9::Unlock, &IDirect3DIndexBuffer9::GetDesc>;
using Declaration9Methods = With<Child9<IDirect3DVertexDeclaration9>, &IDirect3DVertexDeclaration9::GetDeclaration>;
using VertexShader9Methods = With<Child9<IDirect3DVertexShader9>, &IDirect3DVertexShader9::GetFunction>;
using PixelShader9Methods = With<Child9<IDirect3DPixelShader9>, &IDirect3DPixelShader9::GetFunction>;
using StateBlock9Methods = With<Child9<IDirect3DStateBlock9>, &IDirect3DStateBlock9::Capture, &IDirect3DStateBlock9::Apply>;
using Query9Methods = With<Child9<IDirect3DQuery9>, &IDirect3DQuery9::GetType, &IDirect3DQuery9::GetDataSize, &IDirect3DQuery9::Issue, &IDirect3DQuery9::GetData>;

// ================ Direct3D 8 ================

template <class T>
using Resource8Methods = With<Unknown, &T::GetDevice, &T::SetPrivateData, &T::GetPrivateData, &T::FreePrivateData>;
template <class T>
using Managed8Methods = With<Resource8Methods<T>, &T::SetPriority, &T::GetPriority, &T::PreLoad, &T::GetType>;
template <class T>
using Texture8Methods = With<Managed8Methods<T>, &T::SetLOD, &T::GetLOD, &T::GetLevelCount>;

using Direct3D8Methods =
    With<Unknown,
#define M(name) &d8::IDirect3D8::name
         M(RegisterSoftwareDevice), M(GetAdapterCount), M(GetAdapterIdentifier), M(GetAdapterModeCount), M(EnumAdapterModes), M(GetAdapterDisplayMode),
         M(CheckDeviceType), M(CheckDeviceFormat), M(CheckDeviceMultiSampleType), M(CheckDepthStencilMatch), M(GetDeviceCaps), M(GetAdapterMonitor),
         M(CreateDevice)>;
#undef M

using Device8Methods =
    With<Unknown,
#define M(name) &d8::IDirect3DDevice8::name
         M(TestCooperativeLevel), M(GetAvailableTextureMem), M(ResourceManagerDiscardBytes), M(GetDirect3D), M(GetDeviceCaps), M(GetDisplayMode),
         M(GetCreationParameters), M(SetCursorProperties), M(SetCursorPosition), M(ShowCursor), M(CreateAdditionalSwapChain), M(Reset), M(Present),
         M(GetBackBuffer), M(GetRasterStatus), M(SetGammaRamp), M(GetGammaRamp), M(CreateTexture), M(CreateVolumeTexture), M(CreateCubeTexture),
         M(CreateVertexBuffer), M(CreateIndexBuffer), M(CreateRenderTarget), M(CreateDepthStencilSurface), M(CreateImageSurface), M(CopyRects), M(UpdateTexture),
         M(GetFrontBuffer), M(SetRenderTarget), M(GetRenderTarget), M(GetDepthStencilSurface), M(BeginScene), M(EndScene), M(Clear), M(SetTransform),
         M(GetTransform), M(MultiplyTransform), M(SetViewport), M(GetViewport), M(SetMaterial), M(GetMaterial), M(SetLight), M(GetLight), M(LightEnable),
         M(GetLightEnable), M(SetClipPlane), M(GetClipPlane), M(SetRenderState), M(GetRenderState), M(BeginStateBlock), M(EndStateBlock), M(ApplyStateBlock),
         M(CaptureStateBlock), M(DeleteStateBlock), M(CreateStateBlock), M(SetClipStatus), M(GetClipStatus), M(GetTexture), M(SetTexture),
         M(GetTextureStageState), M(SetTextureStageState), M(ValidateDevice), M(GetInfo), M(SetPaletteEntries), M(GetPaletteEntries),
         M(SetCurrentTexturePalette), M(GetCurrentTexturePalette), M(DrawPrimitive), M(DrawIndexedPrimitive), M(DrawPrimitiveUP), M(DrawIndexedPrimitiveUP),
         M(ProcessVertices), M(CreateVertexShader), M(SetVertexShader), M(GetVertexShader), M(DeleteVertexShader), M(SetVertexShaderConstant),
         M(GetVertexShaderConstant), M(GetVertexShaderDeclaration), M(GetVertexShaderFunction), M(SetStreamSource), M(GetStreamSource), M(SetIndices),
         M(GetIndices), M(CreatePixelShader), M(SetPixelShader), M(GetPixelShader), M(DeletePixelShader), M(SetPixelShaderConstant),
         M(GetPixelShaderConstant), M(GetPixelShaderFunction), M(DrawRectPatch), M(DrawTriPatch), M(DeletePatch)>;
#undef M

using SwapChain8Methods = With<Unknown, &d8::IDirect3DSwapChain8::Present, &d8::IDirect3DSwapChain8::GetBackBuffer>;
using Surface8Methods = With<Resource8Methods<d8::IDirect3DSurface8>, &d8::IDirect3DSurface8::GetContainer, &d8::IDirect3DSurface8::GetDesc,
                             &d8::IDirect3DSurface8::LockRect, &d8::IDirect3DSurface8::UnlockRect>;
using Volume8Methods = With<Resource8Methods<d8::IDirect3DVolume8>, &d8::IDirect3DVolume8::GetContainer, &d8::IDirect3DVolume8::GetDesc,
                            &d8::IDirect3DVolume8::LockBox, &d8::IDirect3DVolume8::UnlockBox>;
using Flat8Methods = With<Texture8Methods<d8::IDirect3DTexture8>, &d8::IDirect3DTexture8::GetLevelDesc, &d8::IDirect3DTexture8::GetSurfaceLevel,
                          &d8::IDirect3DTexture8::LockRect, &d8::IDirect3DTexture8::UnlockRect, &d8::IDirect3DTexture8::AddDirtyRect>;
using Cube8Methods = With<Texture8Methods<d8::IDirect3DCubeTexture8>, &d8::IDirect3DCubeTexture8::GetLevelDesc, &d8::IDirect3DCubeTexture8::GetCubeMapSurface,
                          &d8::IDirect3DCubeTexture8::LockRect, &d8::IDirect3DCubeTexture8::UnlockRect, &d8::IDirect3DCubeTexture8::AddDirtyRect>;
using Deep8Methods = With<Texture8Methods<d8::IDirect3DVolumeTexture8>, &d8::IDirect3DVolumeTexture8::GetLevelDesc, &d8::IDirect3DVolumeTexture8::GetVolumeLevel,
                          &d8::IDirect3DVolumeTexture8::LockBox, &d8::IDirect3DVolumeTexture8::UnlockBox, &d8::IDirect3DVolumeTexture8::AddDirtyBox>;
using Vertices8Methods =
    With<Managed8Methods<d8::IDirect3DVertexBuffer8>, &d8::IDirect3DVertexBuffer8::Lock, &d8::IDirect3DVertexBuffer8::Unlock, &d8::IDirect3DVertexBuffer8::GetDesc>;
using Indices8Methods =
    With<Managed8Methods<d8::IDirect3DIndexBuffer8>, &d8::IDirect3DIndexBuffer8::Lock, &d8::IDirect3DIndexBuffer8::Unlock, &d8::IDirect3DIndexBuffer8::GetDesc>;

// ================ All of them ================

// The kinds of object: a name, its methods, and whether calls to it wait for the commands before them.
#define GD_FAMILIES_11(X)                                                                                                                  \
    X(Device11, Device11Methods, false) X(Context11, Context11Methods, true) X(Annotation11, Annotation11Methods, false)                   \
    X(Multithread11, Multithread11Methods, false) X(Maker11, Maker11Methods, true) X(Buffer11, Buffer11Methods, false)                     \
    X(Line11, Line11Methods, false) X(Flat11, Flat11Methods, false) X(Deep11, Deep11Methods, false) X(Srv11, Srv11Methods, false)          \
    X(Uav11, Uav11Methods, false) X(Rtv11, Rtv11Methods, false) X(Dsv11, Dsv11Methods, false) X(Blend11, Blend11Methods, false)            \
    X(Depth11, Depth11Methods, false) X(Raster11, Raster11Methods, false) X(Sampler11, Sampler11Methods, false)                            \
    X(Child11, DeviceChild11, false) X(Query11, Query11Methods, false) X(List11, List11Methods, false) X(Linkage11, Linkage11Methods, false) \
    X(Fence11, Fence11Methods, false) X(DxgiDevice11, DxgiDevice11Methods, true) X(DxgiResource11, DxgiResource11Methods, false) X(DxgiSurface11, DxgiSurface11Methods, true) \
    X(KeyedMutex11, KeyedMutex11Methods, true) X(SwapChain11, SwapChain11Methods, true)
// A device of 10 takes the commands itself, and what is mapped or asked for must come after them.
#define GD_FAMILIES_10(X)                                                                                                                 \
    X(Device10, Device10Methods, true) X(Buffer10, Buffer10Methods, true) X(Line10, Line10Methods, true) X(Flat10, Flat10Methods, true)    \
    X(Deep10, Deep10Methods, true) X(Srv10, Srv10Methods, false) X(Rtv10, Rtv10Methods, false) X(Dsv10, Dsv10Methods, false)              \
    X(Blend10, Blend10Methods, false) X(Depth10, Depth10Methods, false) X(Raster10, Raster10Methods, false)                                \
    X(Sampler10, Sampler10Methods, false) X(Child10, DeviceChild10, false) X(Query10, Query10Methods, true)
#define GD_FAMILIES_9(X)                                                                                                                   \
    X(Direct3D9, Direct3D9Methods, true) X(Device9, Device9Methods, true) X(SwapChain9, SwapChain9Methods, true)                           \
    X(Surface9, Surface9Methods, true) X(Volume9, Volume9Methods, true) X(Flat9, Flat9Methods, true) X(Cube9, Cube9Methods, true)          \
    X(Deep9, Deep9Methods, true) X(Vertices9, Vertices9Methods, true) X(Indices9, Indices9Methods, true)                                   \
    X(Declaration9, Declaration9Methods, true) X(VertexShader9, VertexShader9Methods, true) X(PixelShader9, PixelShader9Methods, true)     \
    X(StateBlock9, StateBlock9Methods, true) X(Query9, Query9Methods, true)
#define GD_FAMILIES_8(X)                                                                                                                   \
    X(Direct3D8, Direct3D8Methods, true) X(Device8, Device8Methods, true) X(SwapChain8, SwapChain8Methods, true)                           \
    X(Surface8, Surface8Methods, true) X(Volume8, Volume8Methods, true) X(Flat8, Flat8Methods, true) X(Cube8, Cube8Methods, true)          \
    X(Deep8, Deep8Methods, true) X(Vertices8, Vertices8Methods, true) X(Indices8, Indices8Methods, true)
#define GD_FAMILIES(X) GD_FAMILIES_11(X) GD_FAMILIES_10(X) GD_FAMILIES_9(X) GD_FAMILIES_8(X)

enum class Family : uint32_t {
#define X(name, methods, waits) name,
    GD_FAMILIES(X)
#undef X
    Count
};
constexpr uint32_t FAMILIES = uint32_t(Family::Count);

namespace numbers {
constexpr uint32_t counts[] = {
#define X(name, methods, waits) methods::COUNT,
    GD_FAMILIES(X)
#undef X
};
constexpr bool waits[] = {
#define X(name, methods, waits) waits,
    GD_FAMILIES(X)
#undef X
};
}  // namespace numbers

// The number of a family's first method. Below them all are the few things the halves ask of each
// other that are no methods.
enum Own : uint32_t { CONNECT, EMPTY, LET_GO_OF, CREATE_11, CREATE_10, CREATE_9, CREATE_8, MEMORY_IN_USE, OWN_COUNT };
constexpr uint32_t firstOf(Family f) {
    uint32_t n = OWN_COUNT;
    for (uint32_t i = 0; i < uint32_t(f); i++) n += numbers::counts[i];
    return n;
}
constexpr uint32_t ALL_METHODS = firstOf(Family::Count);

}  // namespace gd::split
