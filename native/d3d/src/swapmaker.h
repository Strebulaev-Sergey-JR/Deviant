// How GameDeck's dxgi.dll asks its d3d11.dll for a swap chain.
#pragma once
#include <dxgi1_6.h>

namespace gd {

constexpr GUID IID_SwapChainMaker = {0x6a8f2f0e, 0x53c1, 0x4b1c, {0x9f, 0x0b, 0x2f, 0x7c, 0x64, 0xd1, 0xa9, 0xe3}};

struct ISwapChainMaker : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE MakeSwapChain(IDXGIFactory* factory, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
                                                    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* output, IDXGISwapChain1** out) = 0;
};

}  // namespace gd
