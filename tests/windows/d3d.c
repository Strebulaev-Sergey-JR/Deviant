/* Direct3D 11 filling the screen with one colour, counting the frames that get through. */
#define COBJMACROS
#include "common.h"
#include <d3d11.h>

int main(void)
{
    DXGI_SWAP_CHAIN_DESC desc = {0};
    IDXGISwapChain *chain = NULL;
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    ID3D11Texture2D *back = NULL;
    ID3D11RenderTargetView *view = NULL;
    D3D_FEATURE_LEVEL level = 0;
    const float colour[4] = { 1.0f, 0.6f, 0.0f, 1.0f };
    int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    HWND window = CreateWindowA("static", "d3d", WS_POPUP | WS_VISIBLE, 0, 0, width, height, 0, 0, 0, 0);
    HRESULT result;
    DWORD start, frames = 0;
    MSG message;

    desc.BufferCount = 2;
    desc.BufferDesc.Width = width;
    desc.BufferDesc.Height = height;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    result = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                           &desc, &chain, &device, &level, &context);
    note("d3d11 device %08lx level %04x", (unsigned long)result, level);
    if (FAILED(result)) { Sleep(5000); return 1; }
    IDXGISwapChain_GetBuffer(chain, 0, &IID_ID3D11Texture2D, (void **)&back);
    ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)back, NULL, &view);
    start = GetTickCount();
    for (;;)
    {
        while (PeekMessageA(&message, 0, 0, 0, PM_REMOVE)) DispatchMessageA(&message);
        ID3D11DeviceContext_ClearRenderTargetView(context, view, colour);
        result = IDXGISwapChain_Present(chain, 1, 0);
        if (FAILED(result)) { note("d3d11 present %08lx", (unsigned long)result); return 1; }
        if (++frames % 100 == 0) note("d3d11 frames %lu in %lu ms", frames, GetTickCount() - start);
    }
}
