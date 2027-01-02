#include "device9.h"

#include "../src/log.h"

#include <algorithm>

namespace gd {

HRESULT getPrivate(PrivateData& data, REFGUID guid, void* out, DWORD* size) {
    if (!size) return D3DERR_INVALIDCALL;
    UINT room = out ? *size : 0;
    HRESULT hr = data.get(guid, &room, out);
    *size = room;
    if (hr == DXGI_ERROR_NOT_FOUND) return D3DERR_NOTFOUND;
    return hr == DXGI_ERROR_MORE_DATA ? D3DERR_MOREDATA : hr;
}
HRESULT setPrivate(PrivateData& data, REFGUID guid, const void* from, DWORD size, DWORD flags) {
    if (!(flags & D3DSPD_IUNKNOWN)) return data.set(guid, size, from);
    if (size != sizeof(IUnknown*)) return D3DERR_INVALIDCALL;
    return data.set(guid, static_cast<const IUnknown*>(from));
}

AlignedBytes alignedBytes(size_t size) {
    auto p = static_cast<uint8_t*>(sharedMemory(size));
    if (p) memset(p, 0, size);
    return AlignedBytes(p);
}

namespace {

// Of vertices or indices up to this many bytes always go anew together.
constexpr UINT WHOLE = 256 << 10;

bool empty(const D3DBOX& b) { return b.Left >= b.Right || b.Top >= b.Bottom || b.Front >= b.Back; }
bool covers(const D3DBOX& a, const D3DBOX& b) {
    return a.Left <= b.Left && a.Top <= b.Top && a.Front <= b.Front && a.Right >= b.Right && a.Bottom >= b.Bottom && a.Back >= b.Back;
}

void copyRows(uint8_t* to, size_t toPitch, size_t toSlice, const uint8_t* from, size_t fromPitch, size_t fromSlice, size_t bytes, UINT rows, UINT slices) {
    for (UINT z = 0; z < slices; z++) {
        if (toPitch == fromPitch && bytes + 3 >= toPitch) {
            memcpy(to + z * toSlice, from + z * fromSlice, toPitch * (rows - 1) + bytes);
            continue;
        }
        for (UINT y = 0; y < rows; y++) memcpy(to + z * toSlice + y * toPitch, from + z * fromSlice + y * fromPitch, bytes);
    }
}

}  // namespace

// ================ Texels ================

HRESULT Storage9::create() {
    if (!format || !desc.width || !desc.height || !desc.depth) return D3DERR_INVALIDCALL;
    if (inMemory()) return D3D_OK;
    if (desc.format == FORMAT_NULL) return D3D_OK;
    if (!format.chip()) return D3DERR_INVALIDCALL;

    bool drawn = desc.usage & D3DUSAGE_RENDERTARGET;
    ImageDesc d = {desc.depth > 1 || desc.volume ? D3D11_RESOURCE_DIMENSION_TEXTURE3D : D3D11_RESOURCE_DIMENSION_TEXTURE2D, desc.width, desc.height, desc.depth,
                   desc.levels, desc.layers, format.image, desc.samples, D3D11_USAGE_DEFAULT, 0,
                   // Nothing smaller than the game asked for: it may read the texels back.
                   D3D11_CPU_ACCESS_WRITE, 0};
    if (desc.layers == 6) d.misc = D3D11_RESOURCE_MISC_TEXTURECUBE;
    if (desc.texture || !isDepth()) d.bind |= D3D11_BIND_SHADER_RESOURCE;
    if (isDepth()) d.bind |= D3D11_BIND_DEPTH_STENCIL;
    // Bare surfaces may be filled with a colour, which is drawing too.
    else if (drawn || (!desc.texture && format.target)) d.bind |= D3D11_BIND_RENDER_TARGET;
    // Only now is the handle used: what the game gave to hold it may be gone later.
    HANDLE* const shared = std::exchange(desc.shared, nullptr);
    if (shared) {
        d.misc |= D3D11_RESOURCE_MISC_SHARED;
        if (*shared) return open(*shared, d);
    }
    HRESULT hr = device.engine().createImage(d, nullptr, false, image);
    if (FAILED(hr) && d.samples > 1) {
        d.samples = 4;
        hr = device.engine().createImage(d, nullptr, false, image);
        desc.samples = 4;
    }
    if (FAILED(hr)) return hr == E_OUTOFMEMORY ? D3DERR_OUTOFVIDEOMEMORY : D3DERR_INVALIDCALL;
    // What is drawn into begins black, and has nothing to be brought there.
    if (drawn || isDepth())
        for (auto& s : subs_) s.onChip = true;
    if (shared) {
        Com<IDXGIResource> named;
        if (FAILED(interfaceOf(image.get())->QueryInterface(__uuidof(IDXGIResource), reinterpret_cast<void**>(named.put()))) ||
            FAILED(named->GetSharedHandle(shared)))
            return D3DERR_NOTAVAILABLE;
    }
    return D3D_OK;
}

// The texture that another device of this program has made.
HRESULT Storage9::open(HANDLE handle, const ImageDesc& wanted) {
    Com<ID3D11Texture2D1> opened;
    if (FAILED(device.engine().OpenSharedResource(handle, __uuidof(ID3D11Texture2D1), reinterpret_cast<void**>(opened.put())))) return D3DERR_INVALIDCALL;
    Image* found = static_cast<Texture2D*>(opened.get());
    if (found->desc.width != wanted.width || found->desc.height != wanted.height || found->desc.format != wanted.format) return D3DERR_INVALIDCALL;
    image = found;
    for (auto& s : subs_) s.onChip = true;
    return D3D_OK;
}

void Storage9::ask(UINT sub, Sub& into) {
    auto& context = device.context();
    Ref<Image> from = image;
    UINT fromSub = sub;
    if (desc.samples > 1) {
        from = device.resolved(*this);
        fromSub = 0;
        if (!from) return;
    }
    if (!into.coming) {
        ImageDesc d = {D3D11_RESOURCE_DIMENSION_TEXTURE2D, width(sub), height(sub), depth(sub), 1, 1, format.image, 1, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        if (d.depth > 1) d.dimension = D3D11_RESOURCE_DIMENSION_TEXTURE3D;
        if (FAILED(device.engine().createImage(d, nullptr, false, into.coming))) return;
    }
    context.CopySubresourceRegion(interfaceOf(into.coming.get()), 0, 0, 0, 0, interfaceOf(from.get()), fromSub, nullptr);
    into.waiting = true;
}

void Storage9::finishRead(UINT sub) {
    Sub& s = subs_[sub];
    if (!s.waiting) return;
    s.waiting = false;
    auto& context = device.context();
    D3D11_MAPPED_SUBRESOURCE m = {};
    ID3D11Resource* r = interfaceOf(s.coming.get());
    if (s.memory && SUCCEEDED(context.Map(r, 0, D3D11_MAP_READ, 0, &m))) {
        UINT columns = (width(sub) + format.block - 1) / format.block;
        copyRows(s.memory.get(), pitch(sub), slice(sub), static_cast<const uint8_t*>(m.pData), m.RowPitch, m.DepthPitch, size_t(columns) * format.bytes,
                 format.rows(height(sub)), depth(sub));
        context.Unmap(r, 0);
    }
    if (!inMemory()) s.coming = nullptr;
}

uint8_t* Storage9::bytes(UINT sub, bool fetch) {
    Sub& s = subs_[sub];
    if (!s.memory) {
        s.memory = alignedBytes(size(sub));
        if (!s.memory) return nullptr;
        if (fetch && s.onChip && image) {
            if (!format.convert) ask(sub, s);
            s.wantedBack = true;
        }
    }
    finishRead(sub);
    return s.memory.get();
}

void Storage9::add(UINT sub, const D3DBOX& box) {
    D3DBOX b = box, all = whole(sub);
    // Whole blocks only.
    UINT mask = format.block - 1u;
    b.Left &= ~mask;
    b.Top &= ~mask;
    b.Right = std::min((b.Right + mask) & ~mask, all.Right);
    b.Bottom = std::min((b.Bottom + mask) & ~mask, all.Bottom);
    b.Back = std::min(b.Back, all.Back);
    if (empty(b)) return;
    auto& c = subs_[sub].changed;
    if (empty(c)) c = b;
    else c = {std::min(c.Left, b.Left), std::min(c.Top, b.Top), std::max(c.Right, b.Right), std::max(c.Bottom, b.Bottom), std::min(c.Front, b.Front), std::max(c.Back, b.Back)};
    if (std::exchange(dirty, true)) return;
    device.changed(*this);
}

void Storage9::outgrow() {
    if (!ownMips || std::exchange(staleMips, true)) return;
    device.changed(*this);
}

void Storage9::addDirty(UINT layer, const D3DBOX* box) {
    for (UINT level = 0; level < desc.levels; level++) {
        UINT sub = layer * desc.levels + level;
        // What is not in memory is on the chip already.
        if (!subs_[sub].memory) continue;
        D3DBOX b = whole(sub);
        if (box) {
            UINT up = (1u << level) - 1;
            b = {box->Left >> level, box->Top >> level, (box->Right + up) >> level, (box->Bottom + up) >> level, box->Front >> level, (box->Back + up) >> level};
        }
        add(sub, b);
    }
}

HRESULT Storage9::lock(UINT sub, D3DLOCKED_BOX* out, const D3DBOX* box, DWORD flags) {
    if (!out || sub >= subs_.size()) return D3DERR_INVALIDCALL;
    *out = {};
    Sub& s = subs_[sub];
    if (!desc.lockable || s.locked) return D3DERR_INVALIDCALL;
    D3DBOX all = whole(sub), b = box ? *box : all;
    if (empty(b) || !covers(all, b)) {
        // Some games name more than there is.
        if (desc.pool == D3DPOOL_DEFAULT || empty(b)) return D3DERR_INVALIDCALL;
        b = {std::min(b.Left, all.Right), std::min(b.Top, all.Bottom), std::min(b.Right, all.Right), std::min(b.Bottom, all.Bottom), std::min(b.Front, all.Back), std::min(b.Back, all.Back)};
        if (empty(b)) return D3DERR_INVALIDCALL;
    }
    bool over = (flags & D3DLOCK_DISCARD) && (desc.usage & D3DUSAGE_DYNAMIC) && !(flags & D3DLOCK_READONLY);
    if (!bytes(sub, !over)) return E_OUTOFMEMORY;
    s.locked = true;
    s.written = !(flags & (D3DLOCK_READONLY | D3DLOCK_NO_DIRTY_UPDATE));
    s.lockedBox = b;
    *out = {INT(pitch(sub)), INT(slice(sub)), const_cast<uint8_t*>(at(sub, b))};
    return D3D_OK;
}

HRESULT Storage9::unlock(UINT sub) {
    if (sub >= subs_.size() || !subs_[sub].locked) return D3DERR_INVALIDCALL;
    Sub& s = subs_[sub];
    s.locked = false;
    if (s.written) {
        add(sub, s.lockedBox);
        outgrow();
    }
    // The chip may draw into it again at any time, and then the memory would be out of date.
    if (!inMemory() && (desc.usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL))) {
        ready();
        s.memory.reset();
    }
    return D3D_OK;
}

void Storage9::toChip(UINT sub, const D3DBOX& b, const uint8_t* data, UINT rowPitch, UINT slicePitch) {
    if (!image) return;
    std::vector<uint8_t> converted;
    if (format.convert) {
        UINT columns = b.Right - b.Left, rows = b.Bottom - b.Top, slices = b.Back - b.Front, row = columns * image->format.bytes;
        converted.resize(size_t(row) * rows * slices);
        for (UINT z = 0; z < slices; z++)
            for (UINT y = 0; y < rows; y++) format.convert(converted.data() + (size_t(z) * rows + y) * row, data + size_t(z) * slicePitch + size_t(y) * rowPitch, columns);
        data = converted.data();
        rowPitch = row;
        slicePitch = row * rows;
    }
    D3D11_BOX box = {b.Left, b.Top, b.Front, b.Right, b.Bottom, b.Back};
    device.context().UpdateSubresource(resource(), sub, covers(b, whole(sub)) ? nullptr : &box, data, rowPitch, slicePitch);
    subs_[sub].onChip = true;
}

void Storage9::upload(UINT sub) {
    Sub& s = subs_[sub];
    if (empty(s.changed) || !s.memory) return;
    D3DBOX b = s.onChip ? s.changed : whole(sub);
    toChip(sub, b, at(sub, b), pitch(sub), slice(sub));
    s.changed = {};
    // A game that wants the texels back once will want them again, and reading them is slow.
    if (!s.locked && !s.wantedBack && !format.convert && !(desc.usage & D3DUSAGE_DYNAMIC)) s.memory.reset();
}

void Storage9::ready() {
    if (!image) return;
    if (dirty) {
        dirty = false;
        for (UINT i = 0; i < subs_.size(); i++) upload(i);
    }
    if (staleMips) {
        staleMips = false;
        if (Srv* all = view(false, 0)) device.context().GenerateMips(all);
    }
}

HRESULT Storage9::copyFrom(Storage9& from, UINT fromSub, const D3DBOX& b, UINT sub, UINT x, UINT y, UINT z) {
    if (from.desc.format != desc.format) return D3DERR_INVALIDCALL;
    const uint8_t* data = from.bytes(fromSub, true);
    if (!data) return E_OUTOFMEMORY;
    data = from.at(fromSub, b);
    D3DBOX to = {x, y, x + b.Right - b.Left, y + b.Bottom - b.Top, z, z + b.Back - b.Front};
    if (!covers(whole(sub), to)) return D3DERR_INVALIDCALL;
    Sub& s = subs_[sub];
    if (inMemory() || s.memory) {
        if (!bytes(sub, true)) return E_OUTOFMEMORY;
        UINT columns = (to.Right - to.Left + format.block - 1) / format.block;
        copyRows(const_cast<uint8_t*>(at(sub, to)), pitch(sub), slice(sub), data, from.pitch(fromSub), from.slice(fromSub), size_t(columns) * format.bytes,
                 format.rows(to.Bottom - to.Top), to.Back - to.Front);
        add(sub, to);
    } else {
        toChip(sub, to, data, from.pitch(fromSub), from.slice(fromSub));
    }
    if (sub % desc.levels == 0) outgrow();
    return D3D_OK;
}

HRESULT Storage9::update(Storage9& from) {
    if (!from.inMemory() || desc.pool != D3DPOOL_DEFAULT || from.desc.format != desc.format || from.desc.layers != desc.layers) return D3DERR_INVALIDCALL;
    // The smaller levels go together; the larger ones the other lacks are left out.
    UINT skip = 0;
    while (skip < from.desc.levels && (from.width(skip) != width(0) || from.height(skip) != height(0) || from.depth(skip) != depth(0))) skip++;
    if (skip == from.desc.levels) return D3DERR_INVALIDCALL;
    UINT levels = ownMips ? 1 : std::min(desc.levels, from.desc.levels - skip);
    for (UINT layer = 0; layer < desc.layers; layer++)
        for (UINT level = 0; level < levels; level++) {
            UINT to = layer * desc.levels + level, source = layer * from.desc.levels + level + skip;
            auto& s = from.subs_[source];
            D3DBOX b = subs_[to].onChip ? s.changed : whole(to);
            if (empty(b)) continue;
            HRESULT hr = copyFrom(from, source, b, to, b.Left, b.Top, b.Front);
            if (FAILED(hr)) return hr;
        }
    for (auto& s : from.subs_) s.changed = {};
    return D3D_OK;
}

HRESULT Storage9::read(UINT sub, Storage9& to, UINT toSub) {
    if (!image || to.width(toSub) != width(sub) || to.height(toSub) != height(sub) || to.format.bytes != format.bytes || format.convert) return D3DERR_INVALIDCALL;
    ready();
    Sub& s = to.subs_[toSub];
    if (s.locked || !to.bytes(toSub, false)) return D3DERR_INVALIDCALL;
    ask(sub, s);
    to.add(toSub, to.whole(toSub));
    // The chip can start on it while the game goes on.
    device.context().Flush();
    return D3D_OK;
}

void Storage9::drawnInto(UINT sub) {
    Sub& s = subs_[sub];
    s.onChip = true;
    if (!s.locked && !format.convert) {
        s.memory.reset();
        s.changed = {};
    }
    if (sub % desc.levels == 0) outgrow();
}

// ---- Views ----

Srv* Storage9::view(bool srgb, UINT lod) {
    if (!image) return nullptr;
    srgb = srgb && format.srgb != DXGI_FORMAT_UNKNOWN;
    lod = std::min(lod, desc.levels - 1);
    auto& known = views_[srgb];
    if (known && viewLod_[srgb] == lod) return known.get();
    D3D11_SHADER_RESOURCE_VIEW_DESC1 d = {};
    d.Format = srgb ? format.srgb : format.plain;
    if (image->desc.dimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D) {
        d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
        d.Texture3D = {lod, desc.levels - lod};
    } else if (desc.layers == 6) {
        d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        d.TextureCube = {lod, desc.levels - lod};
    } else {
        d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        d.Texture2D = {lod, desc.levels - lod, 0};
    }
    VkComponentMapping order = format.swizzle();
    Ref<Srv> made = new Srv(&device.engine(), image.get());
    if (FAILED(made->create(&d, &order))) {
        GD_LOG_SOME("no view of a texture of format %d", desc.format);
        return nullptr;
    }
    known = made;
    viewLod_[srgb] = lod;
    return known.get();
}

Rtv* Storage9::target(UINT sub, bool srgb) {
    if (!image || !(image->bind & D3D11_BIND_RENDER_TARGET)) return nullptr;
    srgb = srgb && format.srgb != DXGI_FORMAT_UNKNOWN;
    auto& all = targets_[srgb];
    if (all.empty()) all.resize(subs_.size());
    auto& known = all[sub];
    if (known) return known.get();
    D3D11_RENDER_TARGET_VIEW_DESC1 d = {};
    d.Format = srgb ? format.srgb : format.plain;
    if (desc.samples > 1) {
        d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
    } else if (desc.layers > 1) {
        d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        d.Texture2DArray = {sub % desc.levels, sub / desc.levels, 1, 0};
    } else {
        d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        d.Texture2D = {sub, 0};
    }
    Ref<Rtv> made = new Rtv(&device.engine(), image.get());
    if (FAILED(made->create(&d))) {
        GD_LOG_SOME("no drawing into format %d", desc.format);
        return nullptr;
    }
    known = made;
    return known.get();
}

Dsv* Storage9::depthTarget(UINT sub, bool readOnly) {
    if (!image || !isDepth()) return nullptr;
    auto& all = depths_[readOnly];
    if (all.empty()) all.resize(subs_.size());
    auto& known = all[sub];
    if (known) return known.get();
    D3D11_DEPTH_STENCIL_VIEW_DESC d = {};
    d.Format = format.depth;
    if (readOnly) d.Flags = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;
    if (desc.samples > 1) {
        d.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
    } else if (desc.layers > 1) {
        d.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        d.Texture2DArray = {sub % desc.levels, sub / desc.levels, 1};
    } else {
        d.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        d.Texture2D = {sub};
    }
    Ref<Dsv> made = new Dsv(&device.engine(), image.get());
    if (FAILED(made->create(&d))) return nullptr;
    known = made;
    return known.get();
}

// ================ Surfaces and volumes ================

HRESULT Surface9::GetContainer(REFIID iid, void** out) {
    if (!out) return D3DERR_INVALIDCALL;
    if (parent_) return parent_->QueryInterface(iid, out);
    return device()->QueryInterface(iid, out);
}

HRESULT Surface9::GetDesc(D3DSURFACE_DESC* out) {
    if (!out) return D3DERR_INVALIDCALL;
    auto& d = storage->desc;
    *out = {d.format, D3DRTYPE_SURFACE, d.usage, d.pool, d.multisample, d.quality, width(), height()};
    return D3D_OK;
}

bool Surface9::boxOf(const RECT* rect, D3DBOX& out) const {
    out = whole();
    if (!rect) return true;
    if (rect->left < 0 || rect->top < 0 || rect->left >= rect->right || rect->top >= rect->bottom || UINT(rect->right) > out.Right || UINT(rect->bottom) > out.Bottom) return false;
    out = {UINT(rect->left), UINT(rect->top), UINT(rect->right), UINT(rect->bottom), 0, 1};
    return true;
}

namespace {

HRESULT lockRect(Storage9& storage, UINT sub, D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) {
    if (!out) return D3DERR_INVALIDCALL;
    auto entered = storage.device.enter();
    *out = {};
    D3DBOX box;
    if (rect) {
        if (rect->left < 0 || rect->top < 0) return D3DERR_INVALIDCALL;
        box = {UINT(rect->left), UINT(rect->top), UINT(rect->right), UINT(rect->bottom), 0, 1};
    }
    D3DLOCKED_BOX locked;
    HRESULT hr = storage.lock(sub, &locked, rect ? &box : nullptr, flags);
    if (SUCCEEDED(hr)) *out = {locked.RowPitch, locked.pBits};
    return hr;
}
HRESULT unlock(Storage9& storage, UINT sub) {
    auto entered = storage.device.enter();
    return storage.unlock(sub);
}

}  // namespace

HRESULT Surface9::LockRect(D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) { return lockRect(*storage, sub, out, rect, flags); }
HRESULT Surface9::UnlockRect() { return unlock(*storage, sub); }

HRESULT Surface9::GetDC(HDC* out) {
    if (!out || dc_) return D3DERR_INVALIDCALL;
    WORD bits;
    DWORD masks[3] = {};
    switch (storage->desc.format) {
    case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: bits = 32; break;
    case D3DFMT_R8G8B8: bits = 24; break;
    case D3DFMT_X1R5G5B5: bits = 16; break;
    case D3DFMT_R5G6B5: bits = 16; masks[0] = 0xF800; masks[1] = 0x7E0; masks[2] = 0x1F; break;
    default: return D3DERR_INVALIDCALL;
    }
    D3DLOCKED_RECT locked;
    HRESULT hr = LockRect(&locked, nullptr, 0);
    if (FAILED(hr)) return hr;
    // Windows draws into a picture of its own, whose rows lie just as these do.
    struct {
        BITMAPINFOHEADER head;
        DWORD masks[3];
    } info = {};
    info.head = {sizeof info.head, LONG(width()), -LONG(height()), 1, bits, DWORD(masks[0] ? BI_BITFIELDS : BI_RGB), 0, 0, 0, 0, 0};
    memcpy(info.masks, masks, sizeof masks);
    dc_ = CreateCompatibleDC(nullptr);
    bitmap_ = CreateDIBSection(dc_, reinterpret_cast<BITMAPINFO*>(&info), DIB_RGB_COLORS, &dots_, nullptr, 0);
    if (!dc_ || !bitmap_ || !dots_) {
        if (bitmap_) DeleteObject(bitmap_);
        if (dc_) DeleteDC(dc_);
        dc_ = nullptr;
        bitmap_ = nullptr;
        UnlockRect();
        return D3DERR_INVALIDCALL;
    }
    memcpy(dots_, locked.pBits, storage->size(sub));
    bits_ = locked.pBits;
    before_ = SelectObject(dc_, bitmap_);
    *out = dc_;
    return D3D_OK;
}

HRESULT Surface9::ReleaseDC(HDC dc) {
    if (!dc_ || dc != dc_) return D3DERR_INVALIDCALL;
    GdiFlush();
    memcpy(bits_, dots_, storage->size(sub));
    SelectObject(dc_, before_);
    DeleteObject(bitmap_);
    DeleteDC(dc_);
    dc_ = nullptr;
    bitmap_ = nullptr;
    return UnlockRect();
}

HRESULT Volume9::GetDesc(D3DVOLUME_DESC* out) {
    if (!out) return D3DERR_INVALIDCALL;
    auto& d = storage->desc;
    *out = {d.format, D3DRTYPE_VOLUME, d.usage, d.pool, storage->width(sub), storage->height(sub), storage->depth(sub)};
    return D3D_OK;
}
HRESULT Volume9::LockBox(D3DLOCKED_BOX* out, const D3DBOX* box, DWORD flags) {
    auto entered = storage->device.enter();
    return storage->lock(sub, out, box, flags);
}
HRESULT Volume9::UnlockBox() { return unlock(*storage, sub); }

// ================ Textures ================

Texels* texelsOf(IDirect3DBaseTexture9* texture) {
    void* found = nullptr;
    return texture && SUCCEEDED(texture->QueryInterface(IID_Texels, &found)) ? static_cast<Texels*>(found) : nullptr;
}

template <class Interface>
DWORD Texture9<Interface>::SetLOD(DWORD lod) {
    if (this->storage->desc.pool != D3DPOOL_MANAGED) return 0;
    auto entered = this->device()->enter();
    DWORD old = std::exchange(this->lod, std::min<DWORD>(lod, this->storage->desc.levels - 1));
    if (old != this->lod) this->device()->textureChanged(this);
    return old;
}

Flat9::Flat9(Device9* device, Ref<Storage9> given) : Texture9(device, std::move(given), D3DRTYPE_TEXTURE) {
    for (UINT i = 0; i < storage->desc.levels; i++) surfaces_.push_back(new Surface9(device, storage, i, this, this));
}
HRESULT Flat9::GetLevelDesc(UINT level, D3DSURFACE_DESC* out) { return has(level) ? surfaces_[level]->GetDesc(out) : D3DERR_INVALIDCALL; }
HRESULT Flat9::GetSurfaceLevel(UINT level, IDirect3DSurface9** out) {
    if (!out || !has(level)) return D3DERR_INVALIDCALL;
    *out = referenced<IDirect3DSurface9>(surfaces_[level].get());
    return D3D_OK;
}
HRESULT Flat9::LockRect(UINT level, D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) {
    return has(level) ? lockRect(*storage, level, out, rect, flags) : D3DERR_INVALIDCALL;
}
HRESULT Flat9::UnlockRect(UINT level) { return has(level) ? unlock(*storage, level) : D3DERR_INVALIDCALL; }

namespace {

HRESULT dirtyRect(Storage9& storage, UINT layer, const RECT* rect) {
    auto entered = storage.device.enter();
    D3DBOX box;
    if (rect) {
        if (rect->left < 0 || rect->top < 0 || rect->right <= rect->left || rect->bottom <= rect->top) return D3DERR_INVALIDCALL;
        box = {UINT(rect->left), UINT(rect->top), UINT(rect->right), UINT(rect->bottom), 0, 1};
    }
    storage.addDirty(layer, rect ? &box : nullptr);
    return D3D_OK;
}

}  // namespace

HRESULT Flat9::AddDirtyRect(const RECT* rect) { return dirtyRect(*storage, 0, rect); }

Cube9::Cube9(Device9* device, Ref<Storage9> given) : Texture9(device, std::move(given), D3DRTYPE_CUBETEXTURE) {
    for (UINT i = 0; i < storage->count(); i++) surfaces_.push_back(new Surface9(device, storage, i, this, this));
}
HRESULT Cube9::GetLevelDesc(UINT level, D3DSURFACE_DESC* out) { return has(level) ? surfaces_[level]->GetDesc(out) : D3DERR_INVALIDCALL; }
HRESULT Cube9::GetCubeMapSurface(D3DCUBEMAP_FACES face, UINT level, IDirect3DSurface9** out) {
    Surface9* found = at(face, level);
    if (!out || !found) return D3DERR_INVALIDCALL;
    *out = referenced<IDirect3DSurface9>(found);
    return D3D_OK;
}
HRESULT Cube9::LockRect(D3DCUBEMAP_FACES face, UINT level, D3DLOCKED_RECT* out, const RECT* rect, DWORD flags) {
    Surface9* found = at(face, level);
    return found ? lockRect(*storage, found->sub, out, rect, flags) : D3DERR_INVALIDCALL;
}
HRESULT Cube9::UnlockRect(D3DCUBEMAP_FACES face, UINT level) {
    Surface9* found = at(face, level);
    return found ? unlock(*storage, found->sub) : D3DERR_INVALIDCALL;
}
HRESULT Cube9::AddDirtyRect(D3DCUBEMAP_FACES face, const RECT* rect) { return UINT(face) < 6 ? dirtyRect(*storage, face, rect) : D3DERR_INVALIDCALL; }

Deep9::Deep9(Device9* device, Ref<Storage9> given) : Texture9(device, std::move(given), D3DRTYPE_VOLUMETEXTURE) {
    for (UINT i = 0; i < storage->desc.levels; i++) volumes_.push_back(new Volume9(device, storage, i, this));
}
HRESULT Deep9::GetLevelDesc(UINT level, D3DVOLUME_DESC* out) { return has(level) ? volumes_[level]->GetDesc(out) : D3DERR_INVALIDCALL; }
HRESULT Deep9::GetVolumeLevel(UINT level, IDirect3DVolume9** out) {
    if (!out || !has(level)) return D3DERR_INVALIDCALL;
    *out = referenced<IDirect3DVolume9>(volumes_[level].get());
    return D3D_OK;
}
HRESULT Deep9::LockBox(UINT level, D3DLOCKED_BOX* out, const D3DBOX* box, DWORD flags) {
    return has(level) ? volumes_[level]->LockBox(out, box, flags) : D3DERR_INVALIDCALL;
}
HRESULT Deep9::UnlockBox(UINT level) { return has(level) ? volumes_[level]->UnlockBox() : D3DERR_INVALIDCALL; }
HRESULT Deep9::AddDirtyBox(const D3DBOX* box) {
    auto entered = storage->device.enter();
    storage->addDirty(0, box);
    return D3D_OK;
}

// ================ Vertices and indices ================

HRESULT Bytes9::create() {
    // What is not written anew all the time gets read as well, by the game or to begin a new place with, and
    // past the cache that would take long.
    const UINT access = D3D11_CPU_ACCESS_WRITE | (usage & D3DUSAGE_DYNAMIC ? 0 : D3D11_CPU_ACCESS_READ);
    D3D11_BUFFER_DESC d = {size, D3D11_USAGE_DYNAMIC, bind_, access, 0, 0};
    buffer_ = new Buffer(&owner.engine(), owner.engine().gpu(), d);
    return buffer_->create(nullptr) ? D3D_OK : D3DERR_OUTOFVIDEOMEMORY;
}

void Bytes9::renew(const uint8_t* from) {
    Slice s = buffer_->fresh();
    memcpy(s.mapped, from, size);
    buffer_->front = s;
    buffer_->tell(0, size);
    owner.context().emit([b = buffer_, s](Renderer& r) { r.rename(*b, s); });
}

HRESULT Bytes9::lock(UINT offset, UINT count, void** out, DWORD flags) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = nullptr;
    if (offset >= size && size) return D3DERR_INVALIDCALL;
    // No size means all that follows; some games name more than there is.
    if (!count || count > size - offset) count = size - offset;
    const bool dynamic = usage & D3DUSAGE_DYNAMIC, reads = flags & D3DLOCK_READONLY, apart = dynamic && (flags & D3DLOCK_NOOVERWRITE);
    if (dynamic && (flags & D3DLOCK_DISCARD) && !reads) {
        if (!locks_) memory_.reset();
        first_ = last_ = 0;
        if (std::exchange(used_, false)) {
            D3D11_MAPPED_SUBRESOURCE m;
            HRESULT hr = owner.context().Map(buffer_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
            if (FAILED(hr)) return D3DERR_INVALIDCALL;
            owner.changed(*this);
        }
    } else if (memory_) {
        // The chip has all of it, and nobody looks at the part that is written now.
        if (apart && first_ >= last_ && !locks_) memory_.reset();
    } else if (locks_) {
        // Whatever the game holds already has to stay where it is.
    } else if (dynamic ? reads || (used_ && !apart) : used_ && !reads && size > WHOLE && count <= size / 4) {
        memory_ = alignedBytes(size);
        if (!memory_) return E_OUTOFMEMORY;
        memcpy(memory_.get(), buffer_->front.mapped, size);
    } else if (!dynamic && used_ && !reads) {
        renew(buffer_->front.mapped);
        used_ = false;
        owner.changed(*this);
    }
    if (!reads && (memory_ || !buffer_->coherent)) {
        const bool none = first_ >= last_;
        first_ = none ? offset : std::min(first_, offset);
        last_ = none ? offset + count : std::max(last_, offset + count);
        if (memory_) owner.changed(*this);
    }
    locks_++;
    *out = (memory_ ? memory_.get() : buffer_->front.mapped) + offset;
    return D3D_OK;
}

HRESULT Bytes9::unlock() {
    if (locks_) locks_--;
    if (first_ >= last_) return D3D_OK;
    if (memory_) owner.changed(*this);
    else bring();
    return D3D_OK;
}

void Bytes9::bring() {
    if (!memory_) {
        buffer_->tell(first_, last_ - first_);
    } else if (size <= WHOLE || last_ - first_ > size / 4 || (usage & D3DUSAGE_DYNAMIC)) {
        // Small ones go anew as a whole: a part would have to be copied by the chip between two passes.
        renew(memory_.get());
    } else {
        D3D11_BOX box = {first_, 0, 0, last_, 1, 1};
        owner.context().UpdateSubresource(buffer_.get(), 0, &box, memory_.get() + first_, 0, 0);
    }
    // What is still being written has to be told of once more.
    if (!locks_) first_ = last_ = 0;
}

HRESULT Vertices9::Lock(UINT offset, UINT count, void** out, DWORD flags) {
    auto entered = device()->enter();
    return lock(offset, count, out, flags);
}
HRESULT Vertices9::Unlock() {
    auto entered = device()->enter();
    return unlock();
}
HRESULT Indices9::Lock(UINT offset, UINT count, void** out, DWORD flags) {
    auto entered = device()->enter();
    return lock(offset, count, out, flags);
}
HRESULT Indices9::Unlock() {
    auto entered = device()->enter();
    return unlock();
}

template class Texture9<IDirect3DTexture9>;
template class Texture9<IDirect3DCubeTexture9>;
template class Texture9<IDirect3DVolumeTexture9>;

}  // namespace gd
