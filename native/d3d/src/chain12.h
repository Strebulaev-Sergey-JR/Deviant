// The swap chain of Direct3D 12.
#pragma once
#include <dxgi1_6.h>

namespace gd {

// [device] is the queue that the game's frames come from. DXGI_ERROR_UNSUPPORTED where it is none that can show.
HRESULT makeSwapChain12(IUnknown* device, IDXGIFactory* factory, HWND window, const DXGI_SWAP_CHAIN_DESC1& desc,
                        const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGISwapChain1** out);

}  // namespace gd
