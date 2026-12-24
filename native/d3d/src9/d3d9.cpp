// Where Direct3D 9 begins: what there is, and the device.
#include "device9.h"

#include "../src/chip.h"
#include "../src/log.h"
#include "../src/ready.h"

#include <algorithm>

namespace gd {
namespace {

DEVMODEW currentMode() {
    DEVMODEW mode = {};
    mode.dmSize = sizeof mode;
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode)) {
        mode.dmPelsWidth = DWORD(GetSystemMetrics(SM_CXSCREEN));
        mode.dmPelsHeight = DWORD(GetSystemMetrics(SM_CYSCREEN));
    }
    if (mode.dmDisplayFrequency <= 1) mode.dmDisplayFrequency = 60;
    return mode;
}

struct Size {
    UINT width, height, rate;
    bool operator==(const Size&) const = default;
};
const std::vector<Size>& sizes() {
    static const std::vector<Size> known = [] {
        std::vector<Size> all;
        auto add = [&](UINT width, UINT height, UINT rate) {
            Size s = {width, height, rate > 1 ? rate : 60};
            if (std::find(all.begin(), all.end(), s) == all.end()) all.push_back(s);
        };
        DEVMODEW mode = {}, now = currentMode();
        mode.dmSize = sizeof mode;
        UINT width = now.dmPelsWidth, height = now.dmPelsHeight;
        for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &mode); i++) {
            if (mode.dmBitsPerPel != 32) continue;
            add(mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency);
            width = std::max<UINT>(width, mode.dmPelsWidth);
            height = std::max<UINT>(height, mode.dmPelsHeight);
        }
        // Older games know few sizes, and the picture is stretched over the screen anyway.
        static const UINT usual[][2] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 720}, {1280, 1024}, {1366, 768}, {1600, 900}, {1920, 1080}};
        for (auto& u : usual)
            if (u[0] <= width && u[1] <= height && std::none_of(all.begin(), all.end(), [&](auto& s) { return s.width == u[0] && s.height == u[1]; }))
                add(u[0], u[1], now.dmDisplayFrequency);
        add(now.dmPelsWidth, now.dmPelsHeight, now.dmDisplayFrequency);
        std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.width != b.width ? a.width < b.width : a.height != b.height ? a.height < b.height : a.rate < b.rate; });
        return all;
    }();
    return known;
}

bool forScreen(D3DFORMAT f) { return f == D3DFMT_X8R8G8B8 || f == D3DFMT_R5G6B5 || f == D3DFMT_A2R10G10B10; }
bool forPicture(D3DFORMAT f) { return forScreen(f) || f == D3DFMT_A8R8G8B8 || f == D3DFMT_X1R5G5B5 || f == D3DFMT_A1R5G5B5 || f == D3DFMT_A8B8G8R8 || f == D3DFMT_X8B8G8R8; }

}  // namespace

D3DFORMAT screenFormat() { return D3DFMT_X8R8G8B8; }
D3DDISPLAYMODEEX screenMode() {
    DEVMODEW m = currentMode();
    return {sizeof(D3DDISPLAYMODEEX), m.dmPelsWidth, m.dmPelsHeight, m.dmDisplayFrequency, screenFormat(), D3DSCANLINEORDERING_PROGRESSIVE};
}

// ================ What it can do ================

void fillCaps(D3DCAPS9* out) {
    D3DCAPS9& c = *out;
    c = {};
    c.DeviceType = D3DDEVTYPE_HAL;
    c.Caps = D3DCAPS_READ_SCANLINE;
    c.Caps2 = D3DCAPS2_CANAUTOGENMIPMAP | D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_FULLSCREENGAMMA;
    c.Caps3 = D3DCAPS3_ALPHA_FULLSCREEN_FLIP_OR_DISCARD | D3DCAPS3_COPY_TO_VIDMEM | D3DCAPS3_COPY_TO_SYSTEMMEM | D3DCAPS3_LINEAR_TO_SRGB_PRESENTATION;
    c.PresentationIntervals = D3DPRESENT_INTERVAL_ONE | D3DPRESENT_INTERVAL_TWO | D3DPRESENT_INTERVAL_THREE | D3DPRESENT_INTERVAL_FOUR | D3DPRESENT_INTERVAL_IMMEDIATE;
    c.CursorCaps = D3DCURSORCAPS_COLOR | D3DCURSORCAPS_LOWRES;
    c.DevCaps = D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_EXECUTEVIDEOMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TLVERTEXVIDEOMEMORY |
                D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_CANRENDERAFTERFLIP | D3DDEVCAPS_TEXTURENONLOCALVIDMEM |
                D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_DRAWPRIMITIVES2EX | D3DDEVCAPS_HWTRANSFORMANDLIGHT | D3DDEVCAPS_CANBLTSYSTONONLOCAL |
                D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_PUREDEVICE;
    c.PrimitiveMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_COLORWRITEENABLE |
                          D3DPMISCCAPS_CLIPPLANESCALEDPOINTS | D3DPMISCCAPS_CLIPTLVERTS | D3DPMISCCAPS_TSSARGTEMP | D3DPMISCCAPS_BLENDOP | D3DPMISCCAPS_INDEPENDENTWRITEMASKS |
                          D3DPMISCCAPS_PERSTAGECONSTANT | D3DPMISCCAPS_FOGANDSPECULARALPHA | D3DPMISCCAPS_SEPARATEALPHABLEND | D3DPMISCCAPS_MRTINDEPENDENTBITDEPTHS |
                          D3DPMISCCAPS_MRTPOSTPIXELSHADERBLENDING | D3DPMISCCAPS_FOGVERTEXCLAMPED | D3DPMISCCAPS_POSTBLENDSRGBCONVERT;
    c.RasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_MIPMAPLODBIAS |
                   D3DPRASTERCAPS_FOGRANGE | D3DPRASTERCAPS_ANISOTROPY | D3DPRASTERCAPS_WFOG | D3DPRASTERCAPS_ZFOG | D3DPRASTERCAPS_COLORPERSPECTIVE |
                   D3DPRASTERCAPS_SCISSORTEST | D3DPRASTERCAPS_SLOPESCALEDEPTHBIAS | D3DPRASTERCAPS_DEPTHBIAS | D3DPRASTERCAPS_MULTISAMPLE_TOGGLE;
    c.ZCmpCaps = c.AlphaCmpCaps = D3DPCMPCAPS_NEVER | D3DPCMPCAPS_LESS | D3DPCMPCAPS_EQUAL | D3DPCMPCAPS_LESSEQUAL | D3DPCMPCAPS_GREATER | D3DPCMPCAPS_NOTEQUAL |
                                  D3DPCMPCAPS_GREATEREQUAL | D3DPCMPCAPS_ALWAYS;
    c.SrcBlendCaps = c.DestBlendCaps = D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR | D3DPBLENDCAPS_INVSRCCOLOR | D3DPBLENDCAPS_SRCALPHA |
                                       D3DPBLENDCAPS_INVSRCALPHA | D3DPBLENDCAPS_DESTALPHA | D3DPBLENDCAPS_INVDESTALPHA | D3DPBLENDCAPS_DESTCOLOR |
                                       D3DPBLENDCAPS_INVDESTCOLOR | D3DPBLENDCAPS_SRCALPHASAT | D3DPBLENDCAPS_BOTHSRCALPHA | D3DPBLENDCAPS_BOTHINVSRCALPHA |
                                       D3DPBLENDCAPS_BLENDFACTOR;
    c.ShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGGOURAUD;
    c.TextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE | D3DPTEXTURECAPS_PROJECTED |
                    D3DPTEXTURECAPS_CUBEMAP | D3DPTEXTURECAPS_VOLUMEMAP | D3DPTEXTURECAPS_MIPMAP | D3DPTEXTURECAPS_MIPVOLUMEMAP | D3DPTEXTURECAPS_MIPCUBEMAP;
    c.TextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MINFANISOTROPIC | D3DPTFILTERCAPS_MIPFPOINT |
                          D3DPTFILTERCAPS_MIPFLINEAR | D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MAGFANISOTROPIC;
    c.CubeTextureFilterCaps = c.VolumeTextureFilterCaps = c.TextureFilterCaps;
    c.TextureAddressCaps = c.VolumeTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_BORDER |
                                                        D3DPTADDRESSCAPS_INDEPENDENTUV | D3DPTADDRESSCAPS_MIRRORONCE;
    c.LineCaps = D3DLINECAPS_TEXTURE | D3DLINECAPS_ZTEST | D3DLINECAPS_BLEND | D3DLINECAPS_ALPHACMP | D3DLINECAPS_FOG;
    c.MaxTextureWidth = c.MaxTextureHeight = 16384;
    c.MaxVolumeExtent = 2048;
    c.MaxTextureRepeat = 8192;
    c.MaxTextureAspectRatio = 16384;
    c.MaxAnisotropy = 16;
    c.MaxVertexW = 1e10f;
    c.GuardBandLeft = c.GuardBandTop = -32768;
    c.GuardBandRight = c.GuardBandBottom = 32768;
    c.StencilCaps = D3DSTENCILCAPS_KEEP | D3DSTENCILCAPS_ZERO | D3DSTENCILCAPS_REPLACE | D3DSTENCILCAPS_INCRSAT | D3DSTENCILCAPS_DECRSAT | D3DSTENCILCAPS_INVERT |
                    D3DSTENCILCAPS_INCR | D3DSTENCILCAPS_DECR | D3DSTENCILCAPS_TWOSIDED;
    c.FVFCaps = 8 | D3DFVFCAPS_PSIZE;
    c.TextureOpCaps = 0x03FEFFFF;  // all of them but mixing before multiplying
    c.MaxTextureBlendStages = c.MaxSimultaneousTextures = 8;
    c.VertexProcessingCaps = D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_TEXGEN_SPHEREMAP | D3DVTXPCAPS_MATERIALSOURCE7 | D3DVTXPCAPS_DIRECTIONALLIGHTS |
                             D3DVTXPCAPS_POSITIONALLIGHTS | D3DVTXPCAPS_LOCALVIEWER;
    c.MaxActiveLights = 8;
    c.MaxUserClipPlanes = 6;
    c.MaxVertexBlendMatrices = 4;
    c.MaxPointSize = 256;
    c.MaxPrimitiveCount = c.MaxVertexIndex = 0xFFFFFF;
    c.MaxStreams = 16;
    c.MaxStreamStride = 508;
    c.VertexShaderVersion = D3DVS_VERSION(3, 0);
    c.MaxVertexShaderConst = 256;
    c.PixelShaderVersion = D3DPS_VERSION(3, 0);
    c.PixelShader1xMaxValue = 3.402823466e38f;
    c.DevCaps2 = D3DDEVCAPS2_STREAMOFFSET | D3DDEVCAPS2_VERTEXELEMENTSCANSHARESTREAMOFFSET | D3DDEVCAPS2_CAN_STRETCHRECT_FROM_TEXTURES;
    c.NumberOfAdaptersInGroup = 1;
    c.DeclTypes = D3DDTCAPS_UBYTE4 | D3DDTCAPS_UBYTE4N | D3DDTCAPS_SHORT2N | D3DDTCAPS_SHORT4N | D3DDTCAPS_USHORT2N | D3DDTCAPS_USHORT4N | D3DDTCAPS_UDEC3 |
                  D3DDTCAPS_DEC3N | D3DDTCAPS_FLOAT16_2 | D3DDTCAPS_FLOAT16_4;
    c.NumSimultaneousRTs = 4;
    c.StretchRectFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    c.VS20Caps = {D3DVS20CAPS_PREDICATION, 24, 32, 4};
    c.PS20Caps = {D3DPS20CAPS_ARBITRARYSWIZZLE | D3DPS20CAPS_GRADIENTINSTRUCTIONS | D3DPS20CAPS_PREDICATION | D3DPS20CAPS_NODEPENDENTREADLIMIT | D3DPS20CAPS_NOTEXINSTRUCTIONLIMIT,
                  24, 32, 4, 512};
    c.VertexTextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR |
                                D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    c.MaxVShaderInstructionsExecuted = c.MaxPShaderInstructionsExecuted = ~0u;
    c.MaxVertexShader30InstructionSlots = c.MaxPixelShader30InstructionSlots = 32768;
}

// ================ The object games begin with ================

HRESULT Direct3D9::QueryInterface(REFIID iid, void** out) {
    if (extended_) return answer<IDirect3D9Ex, IDirect3D9>(this, iid, out);
    return answer<IDirect3D9>(this, iid, out);
}
HRESULT Direct3D9::RegisterSoftwareDevice(void*) { return D3D_OK; }
UINT Direct3D9::GetAdapterCount() { return 1; }

HRESULT Direct3D9::GetAdapterIdentifier(UINT adapter, DWORD, D3DADAPTER_IDENTIFIER9* out) {
    if (adapter || !out) return D3DERR_INVALIDCALL;
    auto& c = chip();
    *out = {};
    strcpy(out->Driver, "gamedeck.dll");
    WideCharToMultiByte(CP_ACP, 0, c.name, -1, out->Description, sizeof out->Description - 1, nullptr, nullptr);
    strcpy(out->DeviceName, "\\\\.\\DISPLAY1");
    out->DriverVersion.QuadPart = 0x001F000F000A0001ll;
    out->VendorId = c.vendor;
    out->DeviceId = c.device;
    out->DeviceIdentifier = {c.vendor, 0x4744, 0x3900, {}};
    memcpy(out->DeviceIdentifier.Data4, &c.device, sizeof c.device);
    out->WHQLLevel = 1;
    return D3D_OK;
}

UINT Direct3D9::GetAdapterModeCount(UINT adapter, D3DFORMAT format) { return adapter || !forScreen(format) ? 0 : UINT(sizes().size()); }
HRESULT Direct3D9::EnumAdapterModes(UINT adapter, D3DFORMAT format, UINT index, D3DDISPLAYMODE* out) {
    if (!out || index >= GetAdapterModeCount(adapter, format)) return D3DERR_INVALIDCALL;
    auto& s = sizes()[index];
    *out = {s.width, s.height, s.rate, format};
    return D3D_OK;
}
HRESULT Direct3D9::GetAdapterDisplayMode(UINT adapter, D3DDISPLAYMODE* out) {
    if (adapter || !out) return D3DERR_INVALIDCALL;
    D3DDISPLAYMODEEX m = screenMode();
    *out = {m.Width, m.Height, m.RefreshRate, m.Format};
    return D3D_OK;
}
UINT Direct3D9::GetAdapterModeCountEx(UINT adapter, const D3DDISPLAYMODEFILTER* filter) { return GetAdapterModeCount(adapter, filter ? filter->Format : screenFormat()); }
HRESULT Direct3D9::EnumAdapterModesEx(UINT adapter, const D3DDISPLAYMODEFILTER* filter, UINT index, D3DDISPLAYMODEEX* out) {
    D3DDISPLAYMODE m;
    if (!out || FAILED(EnumAdapterModes(adapter, filter ? filter->Format : screenFormat(), index, &m))) return D3DERR_INVALIDCALL;
    *out = {sizeof *out, m.Width, m.Height, m.RefreshRate, m.Format, D3DSCANLINEORDERING_PROGRESSIVE};
    return D3D_OK;
}
HRESULT Direct3D9::GetAdapterDisplayModeEx(UINT adapter, D3DDISPLAYMODEEX* out, D3DDISPLAYROTATION* rotation) {
    if (adapter || !out) return D3DERR_INVALIDCALL;
    *out = screenMode();
    if (rotation) *rotation = D3DDISPLAYROTATION_IDENTITY;
    return D3D_OK;
}
HRESULT Direct3D9::GetAdapterLUID(UINT adapter, LUID* out) {
    if (adapter || !out) return D3DERR_INVALIDCALL;
    *out = chip().luid;
    return D3D_OK;
}
HMONITOR Direct3D9::GetAdapterMonitor(UINT adapter) { return adapter ? nullptr : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY); }

HRESULT Direct3D9::CheckDeviceType(UINT adapter, D3DDEVTYPE type, D3DFORMAT screen, D3DFORMAT picture, WINBOOL windowed) {
    if (adapter) return D3DERR_INVALIDCALL;
    if (type != D3DDEVTYPE_HAL || !forScreen(screen)) return D3DERR_NOTAVAILABLE;
    if (picture == D3DFMT_UNKNOWN) return windowed ? D3D_OK : D3DERR_NOTAVAILABLE;
    return forPicture(picture) ? D3D_OK : D3DERR_NOTAVAILABLE;
}

HRESULT Direct3D9::CheckDeviceFormat(UINT adapter, D3DDEVTYPE type, D3DFORMAT screen, DWORD usage, D3DRESOURCETYPE resource, D3DFORMAT format) {
    if (adapter) return D3DERR_INVALIDCALL;
    if (type != D3DDEVTYPE_HAL || !forScreen(screen)) return D3DERR_NOTAVAILABLE;
    // What the makers of graphics chips have added is asked for as if it were formats.
    if (format == fourcc('A', 'T', 'O', 'C') || format == fourcc('I', 'N', 'S', 'T')) return resource == D3DRTYPE_SURFACE ? D3D_OK : D3DERR_NOTAVAILABLE;
    const Format9& f = format9(format);
    if (!f) return D3DERR_NOTAVAILABLE;
    if (resource == D3DRTYPE_VERTEXBUFFER) return format == D3DFMT_VERTEXDATA ? D3D_OK : D3DERR_NOTAVAILABLE;
    if (resource == D3DRTYPE_INDEXBUFFER) return format == D3DFMT_INDEX16 || format == D3DFMT_INDEX32 ? D3D_OK : D3DERR_NOTAVAILABLE;
    if (format == FORMAT_NULL) return usage & D3DUSAGE_RENDERTARGET ? D3D_OK : D3DERR_NOTAVAILABLE;
    if (!f.chip()) return D3DERR_NOTAVAILABLE;
    bool deep = f.depth != DXGI_FORMAT_UNKNOWN, volume = resource == D3DRTYPE_VOLUME || resource == D3DRTYPE_VOLUMETEXTURE;
    if (deep != ((usage & D3DUSAGE_DEPTHSTENCIL) != 0) && !(deep && !usage && resource == D3DRTYPE_SURFACE)) return D3DERR_NOTAVAILABLE;
    if (deep && volume) return D3DERR_NOTAVAILABLE;
    if ((usage & D3DUSAGE_RENDERTARGET) && (!f.target || volume)) return D3DERR_NOTAVAILABLE;
    if ((usage & D3DUSAGE_QUERY_SRGBREAD) && f.srgb == DXGI_FORMAT_UNKNOWN) return D3DERR_NOTAVAILABLE;
    if ((usage & D3DUSAGE_QUERY_SRGBWRITE) && (f.srgb == DXGI_FORMAT_UNKNOWN || !f.target)) return D3DERR_NOTAVAILABLE;
    if ((usage & D3DUSAGE_QUERY_POSTPIXELSHADER_BLENDING) && !f.target) return D3DERR_NOTAVAILABLE;
    if (usage & D3DUSAGE_DMAP) return D3DERR_NOTAVAILABLE;
    if ((usage & D3DUSAGE_AUTOGENMIPMAP) && (f.block > 1 || deep || volume)) return D3DOK_NOAUTOGEN;
    return D3D_OK;
}

HRESULT Direct3D9::CheckDeviceMultiSampleType(UINT adapter, D3DDEVTYPE type, D3DFORMAT format, WINBOOL, D3DMULTISAMPLE_TYPE samples, DWORD* levels) {
    if (levels) *levels = 1;
    if (adapter || samples > D3DMULTISAMPLE_16_SAMPLES) return D3DERR_INVALIDCALL;
    const Format9& f = format9(format);
    if (type != D3DDEVTYPE_HAL || !f) return D3DERR_NOTAVAILABLE;
    if (samples == D3DMULTISAMPLE_NONE) return D3D_OK;
    if (!f.target && f.depth == DXGI_FORMAT_UNKNOWN) return D3DERR_NOTAVAILABLE;
    // What is read as a texture has one sample.
    if (format == FORMAT_INTZ || format == FORMAT_DF24 || format == FORMAT_DF16) return D3DERR_NOTAVAILABLE;
    if (samples == D3DMULTISAMPLE_NONMASKABLE) {
        if (levels) *levels = 2;
        return D3D_OK;
    }
    return samples == D3DMULTISAMPLE_2_SAMPLES || samples == D3DMULTISAMPLE_4_SAMPLES ? D3D_OK : D3DERR_NOTAVAILABLE;
}
HRESULT Direct3D9::CheckDepthStencilMatch(UINT adapter, D3DDEVTYPE type, D3DFORMAT, D3DFORMAT target, D3DFORMAT depth) {
    if (adapter) return D3DERR_INVALIDCALL;
    return type == D3DDEVTYPE_HAL && format9(target).target && format9(depth).depth != DXGI_FORMAT_UNKNOWN ? D3D_OK : D3DERR_NOTAVAILABLE;
}
HRESULT Direct3D9::CheckDeviceFormatConversion(UINT adapter, D3DDEVTYPE type, D3DFORMAT from, D3DFORMAT to) {
    if (adapter) return D3DERR_INVALIDCALL;
    return type == D3DDEVTYPE_HAL && format9(from).chip() && format9(to).target ? D3D_OK : D3DERR_NOTAVAILABLE;
}
HRESULT Direct3D9::GetDeviceCaps(UINT adapter, D3DDEVTYPE type, D3DCAPS9* out) {
    if (adapter || !out) return D3DERR_INVALIDCALL;
    if (type == D3DDEVTYPE_SW) return D3DERR_NOTAVAILABLE;
    fillCaps(out);
    out->DeviceType = type;
    return D3D_OK;
}

HRESULT Direct3D9::make(UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags, D3DPRESENT_PARAMETERS* parameters, bool extended, Device9** out) {
    *out = nullptr;
    if (adapter || !parameters) return D3DERR_INVALIDCALL;
    if (!focus && !parameters->hDeviceWindow) return D3DERR_INVALIDCALL;
    if (type != D3DDEVTYPE_HAL) return D3DERR_NOTAVAILABLE;
    Device* engine = nullptr;
    HRESULT hr = createDevice(nullptr, 0, nullptr, 0, &engine);
    if (FAILED(hr)) {
        log("no device (%#lx)", hr);
        return D3DERR_NOTAVAILABLE;
    }
    Com<Device9> made = new Device9(this, engine, {adapter, type, focus, flags}, extended);
    engine->Release();
    hr = made->create(parameters);
    if (FAILED(hr)) return hr;
    *out = made.take();
    return D3D_OK;
}
HRESULT Direct3D9::CreateDevice(UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags, D3DPRESENT_PARAMETERS* parameters, IDirect3DDevice9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    Device9* made;
    HRESULT hr = make(adapter, type, focus, flags, parameters, extended_, &made);
    *out = made;
    return hr;
}
HRESULT Direct3D9::CreateDeviceEx(UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags, D3DPRESENT_PARAMETERS* parameters, D3DDISPLAYMODEEX*, IDirect3DDevice9Ex** out) {
    if (!out) return D3DERR_INVALIDCALL;
    Device9* made;
    HRESULT hr = make(adapter, type, focus, flags, parameters, true, &made);
    *out = made;
    return hr;
}

}  // namespace gd

// ================ What d3d9.dll exports ================

using namespace gd;

extern "C" HRESULT WINAPI Direct3DCreate9Ex(UINT version, IDirect3D9Ex** out) {
    if (!out) return D3DERR_INVALIDCALL;
    if (forSteam())
        if (auto make = reinterpret_cast<HRESULT(WINAPI*)(UINT, IDirect3D9Ex**)>(ready("d3d9.dll", "Direct3DCreate9Ex"))) return make(version, out);
    *out = referenced<IDirect3D9Ex>(new Direct3D9(true));
    return D3D_OK;
}
extern "C" IDirect3D9* WINAPI Direct3DCreate9(UINT version) {
    if (forSteam())
        if (auto make = reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(ready("d3d9.dll", "Direct3DCreate9"))) return make(version);
    return referenced<IDirect3D9>(new Direct3D9(false));
}

// Names for stretches of commands, which nobody reads here.
extern "C" int WINAPI D3DPERF_BeginEvent(D3DCOLOR, LPCWSTR) { return 0; }
extern "C" int WINAPI D3DPERF_EndEvent() { return 0; }
extern "C" void WINAPI D3DPERF_SetMarker(D3DCOLOR, LPCWSTR) {}
extern "C" void WINAPI D3DPERF_SetRegion(D3DCOLOR, LPCWSTR) {}
extern "C" WINBOOL WINAPI D3DPERF_QueryRepeatFrame() { return FALSE; }
extern "C" void WINAPI D3DPERF_SetOptions(DWORD) {}
extern "C" DWORD WINAPI D3DPERF_GetStatus() { return 0; }
extern "C" void* WINAPI Direct3DShaderValidatorCreate9() { return nullptr; }
extern "C" void WINAPI DebugSetMute() {}
