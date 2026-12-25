// What d3d9.dll exports.
#include "device9.h"

#include "../src/ready.h"

#ifdef __i386__
#include "../split/game/front.h"
#endif

using namespace gd;

static IDirect3D9Ex* make(bool extended) {
#ifdef __i386__
    // The engine may be there as the phone's own code.
    if (split::connected())
        if (IDirect3D9Ex* made = split::create9(extended)) return made;
#endif
    return referenced<IDirect3D9Ex>(new Direct3D9(extended));
}

extern "C" HRESULT WINAPI Direct3DCreate9Ex(UINT version, IDirect3D9Ex** out) {
    if (!out) return D3DERR_INVALIDCALL;
    if (forSteam())
        if (auto make = reinterpret_cast<HRESULT(WINAPI*)(UINT, IDirect3D9Ex**)>(ready("d3d9.dll", "Direct3DCreate9Ex"))) return make(version, out);
    *out = make(true);
    return D3D_OK;
}
extern "C" IDirect3D9* WINAPI Direct3DCreate9(UINT version) {
    if (forSteam())
        if (auto make = reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(ready("d3d9.dll", "Direct3DCreate9"))) return make(version);
    return make(false);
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
