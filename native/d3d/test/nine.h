// What the tests of Direct3D 9 share: one device, begun anew for each of them.
#pragma once
#include "check.h"

#include <d3d9.h>

constexpr UINT SIDE = 64;

// The device with nothing set on it, drawing into a picture of SIDE by SIDE. Null when there is none.
IDirect3DDevice9* nine(bool depth = true, D3DMULTISAMPLE_TYPE samples = D3DMULTISAMPLE_NONE);
IDirect3D9* direct3D9();
HWND window9();

P<IDirect3DVertexShader9> vertex9(IDirect3DDevice9* d, const char* source, const char* target = "vs_3_0", const char* entry = "vs");
P<IDirect3DPixelShader9> pixel9(IDirect3DDevice9* d, const char* source, const char* target = "ps_3_0", const char* entry = "ps");
P<IDirect3DVertexDeclaration9> declaration9(IDirect3DDevice9* d, std::vector<D3DVERTEXELEMENT9> elements);
// Of one level, with these texels.
P<IDirect3DTexture9> texture9(IDirect3DDevice9* d, UINT width, UINT height, D3DFORMAT format, const void* texels, UINT pitch, D3DPOOL pool = D3DPOOL_MANAGED);

struct Seen {
    UINT width = 0, height = 0;
    std::vector<D3DCOLOR> texels;
    D3DCOLOR at(UINT x, UINT y) const { return x < width && y < height ? texels[y * width + x] : 0; }
};
// What was drawn into [surface], else into the first target.
Seen seen(IDirect3DDevice9* d, IDirect3DSurface9* surface = nullptr);
void expect(const char* file, int line, const Seen& s, UINT x, UINT y, D3DCOLOR want, int near);
#define SEE(picture, x, y, want) expect(__FILE__, __LINE__, picture, x, y, want, 2)
#define SEE_NEAR(picture, x, y, want, near) expect(__FILE__, __LINE__, picture, x, y, want, near)

struct Flat {
    float x, y, z, w;
    D3DCOLOR color;
    float u, v;
};
constexpr DWORD FLAT = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
// A rectangle on the screen, in pixels as Direct3D 9 counts them.
void rectangle(IDirect3DDevice9* d, float left, float top, float right, float bottom, D3DCOLOR color, float z = 0.5f);
// The whole picture, for shaders with float4 POSITION and float2 TEXCOORD0.
void cover(IDirect3DDevice9* d);
