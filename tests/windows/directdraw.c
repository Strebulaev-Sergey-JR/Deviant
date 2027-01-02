/*
 * DirectDraw and Direct3D 7 as old games use them: a surface drawn into by the chip, another filled and
 * copied onto it, both read back; and a screen of 256 colours with a palette, turned over.
 */
#define DIRECT3D_VERSION 0x0700
#include "common.h"
#include <ddraw.h>
#include <d3d.h>

struct corner {
    float x, y, z, w;
    DWORD colour;
};

#define TRY(call) do { HRESULT r = (call); if (FAILED(r)) \
    { note("directdraw failed %08lx at line %d", (unsigned long)r, __LINE__); return 1; } } while (0)

static DWORD pixel(IDirectDrawSurface7 *surface, int x, int y)
{
    DDSURFACEDESC2 d = { sizeof d };
    DWORD value;

    if (FAILED(IDirectDrawSurface7_Lock(surface, NULL, &d, DDLOCK_WAIT | DDLOCK_READONLY, NULL))) return 0x12345678;
    value = ((const DWORD *)((const char *)d.lpSurface + y * d.lPitch))[x] & 0xffffff;
    IDirectDrawSurface7_Unlock(surface, NULL);
    return value;
}

static HRESULT plain(IDirectDraw7 *draw, DWORD caps, int width, int height, IDirectDrawSurface7 **out)
{
    DDSURFACEDESC2 d = { sizeof d };

    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.dwWidth = width;
    d.dwHeight = height;
    d.ddsCaps.dwCaps = caps;
    d.ddpfPixelFormat.dwSize = sizeof d.ddpfPixelFormat;
    d.ddpfPixelFormat.dwFlags = DDPF_RGB;
    d.ddpfPixelFormat.dwRGBBitCount = 32;
    d.ddpfPixelFormat.dwRBitMask = 0xff0000;
    d.ddpfPixelFormat.dwGBitMask = 0x00ff00;
    d.ddpfPixelFormat.dwBBitMask = 0x0000ff;
    return IDirectDraw7_CreateSurface(draw, &d, out, NULL);
}

static int drawing(IDirectDraw7 *draw)
{
    IDirectDrawSurface7 *target, *patch;
    IDirect3D7 *direct3d;
    IDirect3DDevice7 *device;
    DDBLTFX fill = { sizeof fill };
    RECT part = { 0, 0, 32, 32 };
    struct corner corners[3] = {
        { 20, 236, 0.5f, 1, 0xff00ff00 }, { 128, 20, 0.5f, 1, 0xff00ff00 }, { 236, 236, 0.5f, 1, 0xff00ff00 },
    };
    DWORD middle, outside, patched;

    TRY(plain(draw, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY, 256, 256, &target));
    TRY(IDirectDraw7_QueryInterface(draw, &IID_IDirect3D7, (void **)&direct3d));
    TRY(IDirect3D7_CreateDevice(direct3d, &IID_IDirect3DHALDevice, target, &device));
    TRY(IDirect3DDevice7_Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1.0f, 0));
    TRY(IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_LIGHTING, FALSE));
    TRY(IDirect3DDevice7_SetRenderState(device, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE));
    TRY(IDirect3DDevice7_BeginScene(device));
    TRY(IDirect3DDevice7_DrawPrimitive(device, D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, corners, 3, 0));
    TRY(IDirect3DDevice7_EndScene(device));

    TRY(plain(draw, DDSCAPS_OFFSCREENPLAIN, 32, 32, &patch));
    fill.dwFillColor = 0xff0000;
    TRY(IDirectDrawSurface7_Blt(patch, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fill));
    TRY(IDirectDrawSurface7_Blt(target, &part, patch, NULL, DDBLT_WAIT, NULL));

    middle = pixel(target, 128, 160);
    outside = pixel(target, 250, 5);
    patched = pixel(target, 10, 10);
    if (middle == 0x00ff00 && outside == 0x0000ff && patched == 0xff0000) note("directdraw picture right");
    else note("directdraw picture wrong %06lx %06lx %06lx", middle, outside, patched);

    IDirectDrawSurface7_Release(patch);
    IDirect3DDevice7_Release(device);
    IDirect3D7_Release(direct3d);
    IDirectDrawSurface7_Release(target);
    return 0;
}

static int palette_screen(IDirectDraw7 *draw, HWND window)
{
    IDirectDrawSurface7 *front, *back;
    IDirectDrawPalette *palette;
    PALETTEENTRY colours[256];
    DDSURFACEDESC2 d = { sizeof d };
    DDSCAPS2 caps = { DDSCAPS_BACKBUFFER };
    DDBLTFX fill = { sizeof fill };
    unsigned char value = 0;
    int i;

    TRY(IDirectDraw7_SetCooperativeLevel(draw, window, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN));
    TRY(IDirectDraw7_SetDisplayMode(draw, 640, 480, 8, 0, 0));
    d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
    d.dwBackBufferCount = 1;
    TRY(IDirectDraw7_CreateSurface(draw, &d, &front, NULL));
    TRY(IDirectDrawSurface7_GetAttachedSurface(front, &caps, &back));
    for (i = 0; i < 256; i++)
    {
        colours[i].peRed = (BYTE)i;
        colours[i].peGreen = (BYTE)(255 - i);
        colours[i].peBlue = 0;
        colours[i].peFlags = 0;
    }
    TRY(IDirectDraw7_CreatePalette(draw, DDPCAPS_8BIT | DDPCAPS_ALLOW256, colours, &palette, NULL));
    TRY(IDirectDrawSurface7_SetPalette(front, palette));
    fill.dwFillColor = 7;
    TRY(IDirectDrawSurface7_Blt(back, NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fill));
    {
        DDSURFACEDESC2 at = { sizeof at };

        TRY(IDirectDrawSurface7_Lock(back, NULL, &at, DDLOCK_WAIT, NULL));
        value = ((unsigned char *)at.lpSurface)[100 * at.lPitch + 100];
        TRY(IDirectDrawSurface7_Unlock(back, NULL));
    }
    if (value == 7) note("directdraw palette screen right");
    else note("directdraw palette screen wrong %d", value);
    TRY(IDirectDrawSurface7_Flip(front, NULL, DDFLIP_WAIT));
    note("directdraw turned over");

    IDirectDrawPalette_Release(palette);
    IDirectDrawSurface7_Release(front);
    IDirectDraw7_RestoreDisplayMode(draw);
    return 0;
}

int main(void)
{
    HWND window = CreateWindowA("static", "directdraw", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, 0, 0, 0, 0);
    IDirectDraw7 *draw;

    TRY(DirectDrawCreateEx(NULL, (void **)&draw, &IID_IDirectDraw7, NULL));
    TRY(IDirectDraw7_SetCooperativeLevel(draw, window, DDSCL_NORMAL));
    if (drawing(draw)) note("directdraw drawing not done");
    if (palette_screen(draw, window)) note("directdraw palette screen not done");
    note("directdraw done");
    Sleep(30000);
    return 0;
}
