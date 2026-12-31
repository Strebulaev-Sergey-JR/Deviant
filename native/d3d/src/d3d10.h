// Direct3D 10 is another way to say what 11 does. Each object of 11 has a second face with the
// interfaces of 10, made when it is first asked for; both are one object with one reference count.
#pragma once
#include <windows.h>

#include <atomic>
#include <unknwn.h>

#include <d3dcommon.h>
#include <dxgi.h>

struct ID3D10Device;

namespace gd {

class Device;

class Face {
public:
    virtual ~Face() = default;
    virtual HRESULT ask(REFIID iid, void** out) = 0;
};

// Looks for an interface of Direct3D 10 on [owner], whose face is kept in [slot].
template <class Interface>
HRESULT askFace(Interface* owner, Device* device, std::atomic<Face*>& slot, REFIID iid, void** out);

// A device with only its face of 10, as that interface makes it.
HRESULT createDevice10(IDXGIAdapter* adapter, UINT flags, D3D_FEATURE_LEVEL level, ID3D10Device** out);

// The device's own.
Face* makeDeviceFace(Device* device);

}  // namespace gd
