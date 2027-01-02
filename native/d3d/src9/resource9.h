// Textures, surfaces and buffers of Direct3D 9.
#pragma once
#include "../src/context.h"
#include "../src/device.h"
#include "format9.h"

#include <memory>

namespace gd {

class Device9;

// What a game of Direct3D 8 sees of an object: it lives and is counted together with it.
struct Guise {
    virtual ~Guise() = default;
};

// The game's own references keep the device; what is bound is held besides.
template <class Interface, class Base = Counted>
class Object9 : public Interface, public Base {
public:
    template <class... Args>
    explicit Object9(Device9* device, Args&&... args) : Base(std::forward<Args>(args)...), device_(device) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        ULONG n = refs_.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n == 1) {
            this->hold();
            deviceAddRef();
        }
        return n;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        if (!refs_) return 0;  // some games let go once too often
        ULONG n = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) {
            Device9* device = device_;
            this->drop();
            deviceRelease(device);
        }
        return n;
    }
    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9** out) override;
    Device9* device() const { return device_; }
    std::unique_ptr<Guise> guise;

private:
    void deviceAddRef();
    static void deviceRelease(Device9* device);
    Device9* device_;
    std::atomic<ULONG> refs_ = 0;
};

HRESULT getPrivate(PrivateData& data, REFGUID guid, void* out, DWORD* size);
HRESULT setPrivate(PrivateData& data, REFGUID guid, const void* from, DWORD size, DWORD flags);

template <class Interface, class Base = Counted>
class Resource9 : public Object9<Interface, Base> {
public:
    using Object9<Interface, Base>::Object9;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, const void* data, DWORD size, DWORD flags) override { return setPrivate(private_, guid, data, size, flags); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, void* data, DWORD* size) override { return getPrivate(private_, guid, data, size); }
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID guid) override { return private_.set(guid, 0, nullptr); }
    DWORD STDMETHODCALLTYPE SetPriority(DWORD priority) override { return std::exchange(priority_, priority); }
    DWORD STDMETHODCALLTYPE GetPriority() override { return priority_; }
    void STDMETHODCALLTYPE PreLoad() override {}

private:
    PrivateData private_;
    DWORD priority_ = 0;
};

struct StorageDesc {
    UINT width, height, depth = 1, levels = 1, layers = 1;
    D3DFORMAT format;
    DWORD usage = 0;
    D3DPOOL pool = D3DPOOL_DEFAULT;
    UINT samples = 1;
    D3DMULTISAMPLE_TYPE multisample = D3DMULTISAMPLE_NONE;
    DWORD quality = 0;
    bool texture = true;       // may be read by shaders
    bool volume = false;
    bool lockable = true;
    bool discards = false;     // depth that nobody misses once the picture is shown or another takes its turn
    // Of a texture that other devices see: the handle that names one to open, or where a new one's goes.
    HANDLE* shared = nullptr;
};

// Memory that a game may write with the widest instructions.
struct FreeAligned {
    void operator()(uint8_t* p) const { freeShared(p); }
};
using AlignedBytes = std::unique_ptr<uint8_t[], FreeAligned>;
AlignedBytes alignedBytes(size_t size);

// The texels behind a texture or a surface: in the game's memory, on the chip, or both. A copy in
// memory is let go of once the chip has the texels, since a phone has only one memory for both.
class Storage9 final : public Counted {
public:
    Storage9(Device9& device, const StorageDesc& desc) : device(device), desc(desc), format(format9(desc.format)), subs_(desc.levels * desc.layers) {}
    // For what a swap chain shows.
    Storage9(Device9& device, const StorageDesc& desc, Ref<Image> shown) : Storage9(device, desc) {
        image = std::move(shown);
        subs_[0].onChip = true;
    }
    HRESULT create();
    HRESULT open(HANDLE handle, const ImageDesc& wanted);

    UINT count() const { return desc.levels * desc.layers; }
    UINT width(UINT sub) const { return std::max(1u, desc.width >> sub % desc.levels); }
    UINT height(UINT sub) const { return std::max(1u, desc.height >> sub % desc.levels); }
    UINT depth(UINT sub) const { return std::max(1u, desc.depth >> sub % desc.levels); }
    UINT pitch(UINT sub) const { return format.pitch(width(sub)); }
    UINT slice(UINT sub) const { return pitch(sub) * format.rows(height(sub)); }
    size_t size(UINT sub) const { return size_t(slice(sub)) * depth(sub); }
    D3DBOX whole(UINT sub) const { return {0, 0, width(sub), height(sub), 0, depth(sub)}; }

    HRESULT lock(UINT sub, D3DLOCKED_BOX* out, const D3DBOX* box, DWORD flags);
    HRESULT unlock(UINT sub);
    void addDirty(UINT layer, const D3DBOX* box);
    // Brings the chip up to date.
    void ready();
    // The game's rows of [from], which has the same format, go into this.
    HRESULT copyFrom(Storage9& from, UINT fromSub, const D3DBOX& box, UINT sub, UINT x, UINT y, UINT z);
    // The same for all that has changed in [from] since the last time.
    HRESULT update(Storage9& from);
    // Asks the chip for its texels, to be put into the memory of [to] by the time somebody looks.
    HRESULT read(UINT sub, Storage9& to, UINT toSub);
    // The chip has drawn or will draw into it: no copy in memory is of use any more.
    void drawnInto(UINT sub);
    bool lockedNow(UINT sub) const { return subs_[sub].locked; }

    Srv* view(bool srgb, UINT lod);
    Rtv* target(UINT sub, bool srgb);
    Dsv* depthTarget(UINT sub, bool readOnly);
    bool isDepth() const { return format.depth != DXGI_FORMAT_UNKNOWN; }
    bool inMemory() const { return desc.pool == D3DPOOL_SYSTEMMEM || desc.pool == D3DPOOL_SCRATCH; }
    ID3D11Resource* resource() const { return image ? interfaceOf(image.get()) : nullptr; }

    Device9& device;
    StorageDesc desc;
    const Format9& format;
    Ref<Image> image;
    bool ownMips = false;       // made by Direct3D out of the first level,
    bool staleMips = false;     // and not of what is there now
    // The smaller levels are to be made anew.
    void outgrow();
    bool dirty = false;         // whether any part may wait to be brought to the chip

private:
    struct Sub {
        AlignedBytes memory;
        D3DBOX changed = {};    // what the chip lacks; for texels in memory, what was not passed on
        Ref<Image> coming;      // memory the chip copies its texels into
        bool waiting = false;   // whether that is still to be looked at
        bool onChip = false;    // the chip has ever had texels for this
        bool locked = false, written = false, wantedBack = false;
        D3DBOX lockedBox = {};
    };
    // The texels in memory, brought there when only the chip has them.
    uint8_t* bytes(UINT sub, bool fetch);
    void ask(UINT sub, Sub& into);
    void finishRead(UINT sub);
    void toChip(UINT sub, const D3DBOX& box, const uint8_t* data, UINT rowPitch, UINT slicePitch);
    void upload(UINT sub);
    void add(UINT sub, const D3DBOX& box);
    const uint8_t* at(UINT sub, const D3DBOX& box) const {
        return subs_[sub].memory.get() + size_t(box.Front) * slice(sub) + size_t(box.Top / format.block) * pitch(sub) + size_t(box.Left / format.block) * format.bytes;
    }

    std::vector<Sub> subs_;
    Ref<Srv> views_[2];
    UINT viewLod_[2] = {};
    std::vector<Ref<Rtv>> targets_[2];
    std::vector<Ref<Dsv>> depths_[2];
};

class Surface9 final : public Resource9<IDirect3DSurface9> {
public:
    // [parent] is the texture or swap chain it is a part of, and counts its references.
    Surface9(Device9* device, Ref<Storage9> storage, UINT sub, IUnknown* parent, Counted* keeper)
        : Resource9(device), storage(std::move(storage)), sub(sub), parent_(parent), keeper_(keeper) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return parent_ ? parent_->AddRef() : Resource9::AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return parent_ ? parent_->Release() : Resource9::Release(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<IDirect3DSurface9, IDirect3DResource9>(this, iid, out); }
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_SURFACE; }
    HRESULT STDMETHODCALLTYPE GetContainer(REFIID iid, void** out) override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DSURFACE_DESC* out) override;
    HRESULT STDMETHODCALLTYPE LockRect(D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockRect() override;
    HRESULT STDMETHODCALLTYPE GetDC(HDC* out) override;
    HRESULT STDMETHODCALLTYPE ReleaseDC(HDC dc) override;

    // What stays alive while this is bound.
    Counted* keeper() { return keeper_ ? keeper_ : this; }
    UINT width() const { return storage->width(sub); }
    UINT height() const { return storage->height(sub); }
    D3DBOX whole() const { return storage->whole(sub); }
    IUnknown* parent() const { return parent_; }
    // False for a rectangle that does not lie inside.
    bool boxOf(const RECT* rect, D3DBOX& out) const;

    Ref<Storage9> storage;
    const UINT sub;

private:
    IUnknown* parent_;
    Counted* keeper_;
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ before_ = nullptr;
    void *dots_ = nullptr, *bits_ = nullptr;
};

class Volume9 final : public Object9<IDirect3DVolume9> {
public:
    Volume9(Device9* device, Ref<Storage9> storage, UINT sub, IUnknown* parent) : Object9(device), storage(std::move(storage)), sub(sub), parent_(parent) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return parent_->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return parent_->Release(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<IDirect3DVolume9>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, const void* data, DWORD size, DWORD flags) override { return setPrivate(private_, guid, data, size, flags); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, void* data, DWORD* size) override { return getPrivate(private_, guid, data, size); }
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID guid) override { return private_.set(guid, 0, nullptr); }
    HRESULT STDMETHODCALLTYPE GetContainer(REFIID iid, void** out) override { return parent_->QueryInterface(iid, out); }
    HRESULT STDMETHODCALLTYPE GetDesc(D3DVOLUME_DESC* out) override;
    HRESULT STDMETHODCALLTYPE LockBox(D3DLOCKED_BOX* out, const D3DBOX* box, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockBox() override;

    Ref<Storage9> storage;
    const UINT sub;

private:
    IUnknown* parent_;
    PrivateData private_;
};

// What the three kinds of texture have in common, however it was asked for.
struct Texels : Counted {
    explicit Texels(Ref<Storage9> storage) : storage(std::move(storage)) {}
    Ref<Storage9> storage;
    DWORD lod = 0;
    D3DTEXTUREFILTERTYPE mipFilter = D3DTEXF_LINEAR;
    D3DRESOURCETYPE kind = D3DRTYPE_TEXTURE;
    IDirect3DBaseTexture9* self = nullptr;
};
constexpr GUID IID_Texels = {0x2f4f5a80, 0x7f3f, 0x4a3b, {0x9a, 0x51, 0x03, 0x4c, 0x4b, 0x0e, 0x61, 0x72}};
Texels* texelsOf(IDirect3DBaseTexture9* texture);

template <class Interface>
class Texture9 : public Resource9<Interface, Texels> {
public:
    Texture9(Device9* device, Ref<Storage9> storage, D3DRESOURCETYPE kind) : Resource9<Interface, Texels>(device, std::move(storage)) {
        this->kind = kind;
        this->self = this;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (out && iid == IID_Texels) {
            // Asked by this code alone, which counts for itself.
            *out = static_cast<Texels*>(this);
            return S_OK;
        }
        return answer<Interface, IDirect3DBaseTexture9, IDirect3DResource9>(this, iid, out);
    }
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return this->kind; }
    DWORD STDMETHODCALLTYPE SetLOD(DWORD lod) override;
    DWORD STDMETHODCALLTYPE GetLOD() override { return this->lod; }
    DWORD STDMETHODCALLTYPE GetLevelCount() override { return this->storage->ownMips ? 1 : this->storage->desc.levels; }
    HRESULT STDMETHODCALLTYPE SetAutoGenFilterType(D3DTEXTUREFILTERTYPE type) override {
        if (type == D3DTEXF_NONE) return D3DERR_INVALIDCALL;
        this->mipFilter = type;
        return D3D_OK;
    }
    D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE GetAutoGenFilterType() override { return this->mipFilter; }
    void STDMETHODCALLTYPE GenerateMipSubLevels() override {}

protected:
    bool has(UINT level) { return level < this->GetLevelCount(); }
};

class Flat9 final : public Texture9<IDirect3DTexture9> {
public:
    Flat9(Device9* device, Ref<Storage9> storage);
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DSURFACE_DESC* out) override;
    HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT level, IDirect3DSurface9** out) override;
    HRESULT STDMETHODCALLTYPE LockRect(UINT level, D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockRect(UINT level) override;
    HRESULT STDMETHODCALLTYPE AddDirtyRect(const RECT* rect) override;

private:
    std::vector<Ref<Surface9>> surfaces_;
};
class Cube9 final : public Texture9<IDirect3DCubeTexture9> {
public:
    Cube9(Device9* device, Ref<Storage9> storage);
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DSURFACE_DESC* out) override;
    HRESULT STDMETHODCALLTYPE GetCubeMapSurface(D3DCUBEMAP_FACES face, UINT level, IDirect3DSurface9** out) override;
    HRESULT STDMETHODCALLTYPE LockRect(D3DCUBEMAP_FACES face, UINT level, D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockRect(D3DCUBEMAP_FACES face, UINT level) override;
    HRESULT STDMETHODCALLTYPE AddDirtyRect(D3DCUBEMAP_FACES face, const RECT* rect) override;

private:
    Surface9* at(UINT face, UINT level) { return face < 6 && level < GetLevelCount() ? surfaces_[face * storage->desc.levels + level].get() : nullptr; }
    std::vector<Ref<Surface9>> surfaces_;
};
class Deep9 final : public Texture9<IDirect3DVolumeTexture9> {
public:
    Deep9(Device9* device, Ref<Storage9> storage);
    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT level, D3DVOLUME_DESC* out) override;
    HRESULT STDMETHODCALLTYPE GetVolumeLevel(UINT level, IDirect3DVolume9** out) override;
    HRESULT STDMETHODCALLTYPE LockBox(UINT level, D3DLOCKED_BOX* out, const D3DBOX* box, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE UnlockBox(UINT level) override;
    HRESULT STDMETHODCALLTYPE AddDirtyBox(const D3DBOX* box) override;

private:
    std::vector<Ref<Volume9>> volumes_;
};

// The bytes of vertices or indices. A game writes them where the chip reads them. Once something was drawn
// with them it goes on in a new place that begins as the old one was, unless it promises to stay out of the
// way; only for a small part of many bytes there is a copy aside.
class Bytes9 : public Counted {
public:
    Bytes9(Device9& owner, UINT size, DWORD usage, D3DPOOL pool, UINT bind) : owner(owner), size(size), usage(usage), pool(pool), bind_(bind) {}
    HRESULT create();
    HRESULT lock(UINT offset, UINT count, void** out, DWORD flags);
    HRESULT unlock();
    // What to draw with, brought up to date.
    Buffer* ready() {
        used_ = true;
        if (first_ < last_) bring();
        return buffer_.get();
    }

    Device9& owner;
    const UINT size;
    const DWORD usage;
    const D3DPOOL pool;

private:
    void bring();
    // A new place for all of the bytes, which are [from].
    void renew(const uint8_t* from);

    const UINT bind_;
    Ref<Buffer> buffer_;
    AlignedBytes memory_;        // the copy, which then is what counts
    UINT first_ = 0, last_ = 0;  // bytes the game has written or is writing, that the chip was not told of
    UINT locks_ = 0;
    bool used_ = false;          // whether the chip may be reading what is there now
};

class Vertices9 final : public Resource9<IDirect3DVertexBuffer9, Bytes9> {
public:
    Vertices9(Device9* device, UINT size, DWORD usage, DWORD fvf, D3DPOOL pool) : Resource9(device, *device, size, usage, pool, UINT(D3D11_BIND_VERTEX_BUFFER)), fvf(fvf) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<IDirect3DVertexBuffer9, IDirect3DResource9>(this, iid, out); }
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_VERTEXBUFFER; }
    HRESULT STDMETHODCALLTYPE Lock(UINT offset, UINT count, void** out, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE Unlock() override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DVERTEXBUFFER_DESC* out) override {
        *out = {D3DFMT_VERTEXDATA, D3DRTYPE_VERTEXBUFFER, usage, pool, size, fvf};
        return D3D_OK;
    }
    const DWORD fvf;
};
class Indices9 final : public Resource9<IDirect3DIndexBuffer9, Bytes9> {
public:
    Indices9(Device9* device, UINT size, DWORD usage, D3DFORMAT format, D3DPOOL pool) : Resource9(device, *device, size, usage, pool, UINT(D3D11_BIND_INDEX_BUFFER)), format(format) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<IDirect3DIndexBuffer9, IDirect3DResource9>(this, iid, out); }
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_INDEXBUFFER; }
    HRESULT STDMETHODCALLTYPE Lock(UINT offset, UINT count, void** out, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE Unlock() override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DINDEXBUFFER_DESC* out) override {
        *out = {format, D3DRTYPE_INDEXBUFFER, usage, pool, size};
        return D3D_OK;
    }
    const D3DFORMAT format;
};

}  // namespace gd
