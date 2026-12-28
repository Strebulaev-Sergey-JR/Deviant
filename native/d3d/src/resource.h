// Buffers, textures and views of them.
#pragma once
#include "com.h"
#include "d3d10.h"
#include "format.h"

#include <array>

namespace gd {

class Device;

// An object a game got from a device. What the game holds keeps the device alive too.
template <class Interface, class Base = Counted>
class Child : public Interface, public Base {
public:
    template <class... Args>
    explicit Child(Device* device, Args&&... args) : Base(std::forward<Args>(args)...), device_(device) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        ULONG n = refs_.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n == 1) {
            this->hold();
            deviceAddRef();
        }
        return n;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) {
            Device* device = device_;
            this->drop();
            deviceRelease(device);
        }
        return n;
    }
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** out) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, UINT* size, void* data) override { return private_.get(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, UINT size, const void* data) override { return private_.set(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID guid, const IUnknown* object) override { return private_.set(guid, object); }

    Device* device() const { return device_; }
    // The interfaces of Direct3D 10.
    HRESULT face(REFIID iid, void** out) { return askFace<Interface>(this, device_, face_, iid, out); }
    ~Child() override { delete face_.load(); }

private:
    void deviceAddRef();
    static void deviceRelease(Device* device);

    Device* device_;
    std::atomic<ULONG> refs_ = 0;
    std::atomic<Face*> face_ = nullptr;
    PrivateData private_;
};

class Buffer;
class Image;
class View;
struct Keep;

class Resource : public Counted {
public:
    explicit Resource(Gpu& gpu) : gpu(gpu) {}

    Gpu& gpu;
    // Kept by the thread that records: when the chip last had to do with this, by submission and
    // by the stretch between two barriers.
    uint64_t lastUse = 0, writtenIn = 0, readIn = 0, passOf = 0;
    // The submission ahead of which it was written, apart from the order of all else.
    uint64_t earlyUse = 0;
    bool clearWaits = false;
    uint32_t version = 0;  // goes up whenever it is written to
    // Within the submission being put together: the pass and the step that had to do with it last, the
    // pass a copy of it went ahead of, the last that drew into it if nobody has looked at that yet, and
    // the one since which all that is in it was drawn, without being looked at on the way.
    uint64_t usedInPass = 0, wentAhead = 0;
    struct Place {
        uint64_t tape = 0;
        uint32_t step = 0;
    } used, drawn, whole;
    // For how many frames on end it began each of them empty, and whether that was relied upon.
    uint64_t seenIn = 0;
    int32_t anew = 0;
    bool relied = false;
    bool undefined = false;  // the game does not care what is in it
    // Of an image in the store: whether a part of it is gone, and whether it is anything but as the game made it.
    std::atomic<bool> absent = false, altered = false;
    // Kept by the thread that draws, for what the processor reads: the last command that names it.
    uint64_t lastCommand = 0;
    // Since when it is drawn into time and again, and when it last was.
    ULONGLONG drawnSince = 0, drawnAt = 0;
    uint64_t paintedIn = 0;  // the frame in which it, or what was copied into it, was last drawn into
    uint32_t bind = 0;       // D3D11_BIND flags
    bool dxgiOwner = false;  // whether it is what a swap chain shows
    bool shares = false;     // whether other devices see it as well

    virtual Buffer* buffer() { return nullptr; }
    virtual Image* image() { return nullptr; }
};

class Buffer final : public Child<ID3D11Buffer, Resource> {
public:
    Buffer(Device* device, Gpu& gpu, const D3D11_BUFFER_DESC& desc) : Child(device, gpu), desc(desc) { bind = desc.BindFlags; }
    ~Buffer() override;
    bool create(const D3D11_SUBRESOURCE_DATA* data);

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    void STDMETHODCALLTYPE GetType(D3D11_RESOURCE_DIMENSION* out) override { *out = D3D11_RESOURCE_DIMENSION_BUFFER; }
    void STDMETHODCALLTYPE SetEvictionPriority(UINT) override {}
    UINT STDMETHODCALLTYPE GetEvictionPriority() override { return DXGI_RESOURCE_PRIORITY_NORMAL; }
    void STDMETHODCALLTYPE GetDesc(D3D11_BUFFER_DESC* out) override { *out = desc; }

    Buffer* buffer() override { return this; }

    // An unused place for new contents, so that nobody waits for the chip to be done with the old.
    // Any thread. Nothing, with nowhere to write to, when there is no memory for another.
    Slice fresh();
    // Makes [slice] what commands from now on see. The recording thread. One that comes [late], out of a
    // list, is not where the thread that draws goes on writing.
    void rename(const Slice& slice, bool late = false);
    // Tells the chip of these bytes, which the processor has written where commands from now on read them.
    void tell(uint32_t start, uint32_t size) const;
    // Where these bytes are, as long as the game itself was the last to write into it: what the chip writes
    // comes later than anybody could look here. The recording thread.
    const uint8_t* known(uint64_t at, uint32_t bytes) const {
        return renames() && !copied && slice.mapped && at + bytes <= desc.ByteWidth ? slice.mapped + at : nullptr;
    }
    // Whether new contents may simply go to a new place.
    bool renames() const {
        return desc.Usage != D3D11_USAGE_STAGING && !(desc.BindFlags & (D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_RENDER_TARGET)) &&
               !(desc.MiscFlags & (D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX));
    }

    D3D11_BUFFER_DESC desc;
    Slice slice;        // for the recording thread
    Slice front;        // for the thread that draws
    uint32_t stages = 0;  // where it was ever bound: bits of what to bind again, for numbers from the first on, for views from the eighth
    Ref<Buffer> counter;  // how much stream output has written
    bool coherent = true;
    bool copied = false;  // the chip has written into it since the game last wrote all of it. The recording thread.

private:
    // The recording thread is done with it.
    void part(Slice& old);

    Use use_ = Use::Upload;
    std::atomic<Shelf*> shelf_ = nullptr;
    bool late_ = false;  // whether [slice] came out of a list
    Slice aside_;        // where [front] may still be, while it did
};

struct ImageDesc {
    D3D11_RESOURCE_DIMENSION dimension;
    UINT width, height, depth, mips, layers;
    DXGI_FORMAT format;
    UINT samples;
    D3D11_USAGE usage;
    UINT bind, cpu, misc;
    bool turned = false;  // to be kept in the order of bytes that the screen has
};

struct SubresourceLayout {
    VkDeviceSize offset;
    uint32_t rowPitch, slicePitch;
    VkDeviceSize size;
};

// An image that several devices of the program see, there for as long as one of them holds it.
struct SharedImage {
    SharedImage(std::shared_ptr<Gpu> gpu, const ImageDesc& desc, VkImage handle, const Memory& memory);
    ~SharedImage();
    // Null when there is none, or not in this program.
    static std::shared_ptr<SharedImage> find(uint32_t number);

    const std::shared_ptr<Gpu> gpu;  // the one whose memory it is in
    const ImageDesc desc;
    const VkImage handle;
    const Memory memory;
    uint32_t number = 0;  // by which other devices ask for it
    std::shared_ptr<SharedImage> chroma;

    // Whose turn it is, for games that have the devices take turns.
    Mutex lock;
    CONDITION_VARIABLE turned = CONDITION_VARIABLE_INIT;
    uint64_t key = 0;
    const Image* user = nullptr;
};

// What the three kinds of texture have in common.
class Image : public Resource {
public:
    Image(Gpu& gpu, const ImageDesc& desc);
    ~Image() override;
    HRESULT create(const D3D11_SUBRESOURCE_DATA* data);
    // Games have small textures of a single colour for where a shader wants one and they have none. Looks at what
    // is written to [mip] whether this is such a one: the first time while it is made, then on the recording thread.
    void look(uint32_t mip, const void* from, uint32_t rowPitch, bool whole);
    // What such a one gives wherever it is sampled, as the bits of fractions. False when it is none.
    bool oneColour(const Format& as, uint32_t colour[4]) const;
    // Becomes the same image as that of another device.
    void adopt(std::shared_ptr<SharedImage> of);
    // Becomes the colours in the plain memory of [whole], behind its brightness.
    void adoptColours(const Image& whole);
    Image* image() override { return this; }

    VkExtent3D extent(uint32_t mip) const {
        return {std::max(1u, desc.width >> mip), std::max(1u, desc.height >> mip), std::max(1u, desc.depth >> mip)};
    }
    uint32_t subresources() const { return desc.mips * desc.layers; }
    // Whether the smaller kind of it has one mip more than the game knows of, for where many of its texels
    // fall on one pixel. Without it the chip fetches them all, only to skip most.
    bool halves() const { return desc.mips == 1 && desc.layers == 1 && desc.dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D && std::min(desc.width, desc.height) >= 512; }
    // How [mip] lies in plain memory, rows one after another.
    SubresourceLayout packed(uint32_t mip) const;
    // An image like this one with nothing in it, but kept [as] another format, or without the first [less]
    // mips. Unless memory may [grow] it has to fit in where there is room already.
    // [size]: of another size altogether, and to be made large again.
    HRESULT make(VkFormat as, uint32_t less, VkImage& image, Memory& memory, bool grow = true, const VkExtent2D* size = nullptr) const;
    bool viewable(VkFormat as) const;
    // Puts another image in the place of the present one, for all views of it. The recording thread.
    void become(VkImage image, const Memory& memory, VkFormat instead, uint32_t gone, uint8_t ways = 0);
    // Makes those views that could not be had before. The recording thread.
    bool renew();
    // Whether the image has to be made anew for a view that was asked for since.
    bool narrow() const { return waysAsked & ~ways; }
    // Writes a part of an image from memory laid out as [rowPitch] says.
    static void fill(uint8_t* to, const SubresourceLayout& layout, const Format& format, VkExtent3D size, const void* from, uint32_t rowPitch, uint32_t slicePitch);
    // Where in plain memory texels may begin for the chip to copy them.
    static VkDeviceSize alignment(const Format& f) { return f.bytes % 3 ? 16 : 48; }
    VkImageAspectFlags copyAspects() const { return format.aspects & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : format.aspects; }

    ImageDesc desc;
    Format format;
    struct {
        uint32_t texel, mips = 0, version = 0;   // which mips are nothing but this, and as of when
    } same;
    bool depth;                 // whether it is one with depth
    // On a phone with little memory: how many of the largest mips are not kept. The game is not
    // told, and all numbers but those given to Vulkan are the game's.
    uint32_t dropped = 0;
    // The store's: how many more are gone just now, and the format it is kept in, if not its own.
    uint32_t gone = 0;
    VkFormat instead = VK_FORMAT_UNDEFINED;
    std::unique_ptr<Keep> keep;
    std::vector<View*> views;  // behind the lock for views
    // A chip keeps an image compressed only while it knows that nobody will look at it in certain ways.
    // So these are left out until a view needs them, which few games ever do.
    enum Way : uint8_t { AllFormats = 1, Stencil = 2 };
    std::atomic<uint8_t> waysAsked = 0, ways = 0;  // the second of the present image
    // What a swap chain shows may be kept in the order of bytes that the screen has, to be drawn straight
    // into its pictures, until somebody copies it. Changed only behind the lock for views.
    bool turned = false;
    bool shownOnce = false;  // the game has said that it does not count on finding it as it was once it was shown
    VkFormat keptAs() const { return turned ? otherOrder(format.vk) : format.vk; }
    VkImage handle = VK_NULL_HANDLE;
    Memory memory;

    // Of what a scene is drawn into: a smaller one in its place for when the chip has too much to do, and
    // which of the two has in it what the image should have. All of this is the recording thread's.
    struct Little {
        VkImage handle = VK_NULL_HANDLE;
        Memory memory;
        VkExtent2D size = {};
        VkImageView seen = VK_NULL_HANDLE;    // as what the large one is made of again
        uint64_t serial = 0;                  // of that view
        VkImageView whole = VK_NULL_HANDLE;   // the large one, to be drawn into
        VkImage wholeOf = VK_NULL_HANDLE;
    } little;
    bool inFull = true, inLittle = false;
    // Whether it is no good to have it drawn smaller, and how often on end that has shown.
    bool unfit = false;
    uint32_t strange = 0;
    uint64_t strangeIn = 0;
    uint64_t largeIn = 0;  // the frame in which it was last drawn into when the scene was over
    // Has a smaller one of this size, with nothing in it.
    bool lessen(VkExtent2D size);
    void forgetLittle();
    VkImageView drawable();

    // A texture the processor reads or writes is not an image at all but plain memory.
    bool plain = false;
    VkBuffer plainBuffer = VK_NULL_HANDLE;
    std::vector<SubresourceLayout> layouts;

    // Of a picture of a video: its colours, an image half as wide and high. This one is the brightness
    // alone, and what is done to the whole is done to both.
    Ref<Image> chroma;
    // Whether the memory is that of the image these are the colours of.
    bool borrowed = false;
    std::shared_ptr<SharedImage> shared;
};

// What DXGI wants to know of a texture. Its life is that of the texture it is a part of.
class DxgiSurface final : public IDXGISurface2, public IDXGIResource1 {
public:
    DxgiSurface(ID3D11Resource* owner, Image& image) : owner_(owner), image_(image) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return owner_->QueryInterface(iid, out); }
    ULONG STDMETHODCALLTYPE AddRef() override { return owner_->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return owner_->Release(); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, UINT size, const void* data) override { return owner_->SetPrivateData(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID guid, const IUnknown* o) override { return owner_->SetPrivateDataInterface(guid, o); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, UINT* size, void* data) override { return owner_->GetPrivateData(guid, size, data); }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID iid, void** out) override { return GetDevice(iid, out); }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID iid, void** out) override;
    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SURFACE_DESC* out) override;
    HRESULT STDMETHODCALLTYPE Map(DXGI_MAPPED_RECT* out, UINT flags) override;
    HRESULT STDMETHODCALLTYPE Unmap() override;
    HRESULT STDMETHODCALLTYPE GetDC(WINBOOL, HDC*) override { return DXGI_ERROR_INVALID_CALL; }
    HRESULT STDMETHODCALLTYPE ReleaseDC(RECT*) override { return DXGI_ERROR_INVALID_CALL; }
    HRESULT STDMETHODCALLTYPE GetResource(REFIID iid, void** out, UINT* index) override {
        if (index) *index = 0;
        return owner_->QueryInterface(iid, out);
    }
    HRESULT STDMETHODCALLTYPE GetSharedHandle(HANDLE* out) override;
    HRESULT STDMETHODCALLTYPE GetUsage(DXGI_USAGE* out) override;
    HRESULT STDMETHODCALLTYPE SetEvictionPriority(UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetEvictionPriority(UINT* out) override {
        *out = DXGI_RESOURCE_PRIORITY_NORMAL;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateSubresourceSurface(UINT, IDXGISurface2**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE CreateSharedHandle(const SECURITY_ATTRIBUTES* attributes, DWORD access, const WCHAR* name, HANDLE* out) override;

private:
    ID3D11Resource* owner_;
    Image& image_;
};

// The turns that devices take with a shared texture. It too is a part of the texture.
class KeyedMutex final : public IDXGIKeyedMutex {
public:
    KeyedMutex(ID3D11Resource* owner, Image& image) : owner_(owner), image_(image) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return owner_->QueryInterface(iid, out); }
    ULONG STDMETHODCALLTYPE AddRef() override { return owner_->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return owner_->Release(); }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID guid, UINT size, const void* data) override { return owner_->SetPrivateData(guid, size, data); }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID guid, const IUnknown* o) override { return owner_->SetPrivateDataInterface(guid, o); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID guid, UINT* size, void* data) override { return owner_->GetPrivateData(guid, size, data); }
    HRESULT STDMETHODCALLTYPE GetParent(REFIID iid, void** out) override { return GetDevice(iid, out); }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID iid, void** out) override;
    HRESULT STDMETHODCALLTYPE AcquireSync(UINT64 key, DWORD milliseconds) override;
    HRESULT STDMETHODCALLTYPE ReleaseSync(UINT64 key) override;

private:
    ID3D11Resource* owner_;
    Image& image_;
};

// The handle Windows' own way: an object that can be named and passed on. Zero when it is not one of ours.
uint32_t sharedNumber(HANDLE handle);

template <class Interface>
class Texture : public Child<Interface, Image> {
public:
    Texture(Device* device, Gpu& gpu, const ImageDesc& desc) : Child<Interface, Image>(device, gpu, desc), dxgi_(this, *this), turns_(this, *this) {}

    void STDMETHODCALLTYPE GetType(D3D11_RESOURCE_DIMENSION* out) override { *out = this->Image::desc.dimension; }
    void STDMETHODCALLTYPE SetEvictionPriority(UINT) override {}
    UINT STDMETHODCALLTYPE GetEvictionPriority() override { return DXGI_RESOURCE_PRIORITY_NORMAL; }

protected:
    HRESULT dxgi(REFIID iid, void** out) {
        IUnknown* found = nullptr;
        bool surface = this->Image::desc.mips == 1 && this->Image::desc.layers == 1 && this->Image::desc.dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D;
        if (iid == __uuidof(IDXGIResource) || iid == __uuidof(IDXGIResource1)) found = static_cast<IDXGIResource1*>(&dxgi_);
        else if (iid == __uuidof(IDXGIObject) || iid == __uuidof(IDXGIDeviceSubObject)) found = static_cast<IDXGIResource1*>(&dxgi_);
        else if (surface && (iid == __uuidof(IDXGISurface) || iid == __uuidof(IDXGISurface1) || iid == __uuidof(IDXGISurface2))) found = static_cast<IDXGISurface2*>(&dxgi_);
        else if (this->Image::shared && (this->Image::desc.misc & D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX) && iid == __uuidof(IDXGIKeyedMutex)) found = &turns_;
        if (!found) return E_NOINTERFACE;
        found->AddRef();
        *out = found;
        return S_OK;
    }

    DxgiSurface dxgi_;
    KeyedMutex turns_;
};

class Texture1D final : public Texture<ID3D11Texture1D> {
public:
    using Texture::Texture;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    void STDMETHODCALLTYPE GetDesc(D3D11_TEXTURE1D_DESC* out) override;
};
class Texture2D final : public Texture<ID3D11Texture2D1> {
public:
    using Texture::Texture;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    void STDMETHODCALLTYPE GetDesc(D3D11_TEXTURE2D_DESC* out) override;
    void STDMETHODCALLTYPE GetDesc1(D3D11_TEXTURE2D_DESC1* out) override;
};
class Texture3D final : public Texture<ID3D11Texture3D1> {
public:
    using Texture::Texture;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    void STDMETHODCALLTYPE GetDesc(D3D11_TEXTURE3D_DESC* out) override;
    void STDMETHODCALLTYPE GetDesc1(D3D11_TEXTURE3D_DESC1* out) override;
};

// The object behind an interface the game hands back.
Resource* resourceOf(ID3D11Resource* resource);
ID3D11Resource* interfaceOf(Resource* resource);

class View : public Counted {
public:
    explicit View(Resource* resource) : resource(resource), gpu(resource->gpu) {}
    ~View() override;

    Ref<Resource> resource;
    Gpu& gpu;
    // Of an image: which part. [more] has the mip as well that the game does not know of, if there is one.
    VkImageView view = VK_NULL_HANDLE, more = VK_NULL_HANDLE;
    // Makes [view] of what the rest says. False when it cannot be had.
    bool look(VkImageViewType type, VkImageAspectFlags aspects, VkImageUsageFlags usage, bool swizzle);
    // The same again, for what the image is now. The lock for views is held.
    bool lookAgain();
    uint32_t mip = 0, mips = 1, layer = 0, layers = 1;
    Format format;
    VkFormat seenAs = VK_FORMAT_UNDEFINED;  // what the format is for the chip just now
    // Of a buffer: which bytes.
    VkDeviceSize start = 0, bytes = 0;
    bool raw = false;  // read by words, not by a format

    uint64_t serial = 0, moreSerial = 0;  // of [view] and [more]
    // The same of the smaller image, if there is one. The recording thread.
    VkImageView small();
    VkImageView littleView = VK_NULL_HANDLE;
    uint64_t littleSerial = 0;

    // The view of a buffer with a format, for where its contents are now. Null when it cannot be had.
    struct Texels {
        Slice slice;
        VkBufferView view;
        uint64_t serial;
    };
    const Texels* texels(const Slice& slice);

    bool overlaps(const View& o) const {
        if (!(resource == o.resource.get())) return false;
        if (resource->buffer()) return start < o.start + o.bytes && o.start < start + bytes;
        if (mip >= o.mip + o.mips || o.mip >= mip + mips) return false;
        // The slices of a volume are no layers.
        return resource->image()->desc.depth > 1 || (layer < o.layer + o.layers && o.layer < layer + layers);
    }

private:
    std::vector<Texels> texels_;
    VkImageViewType type_ = VK_IMAGE_VIEW_TYPE_2D;
    VkImageAspectFlags aspects_ = 0;
    VkImageUsageFlags usage_ = 0;
    bool swizzle_ = false, listed_ = false;
};

template <class Interface>
class ViewOf : public Child<Interface, View> {
public:
    ViewOf(Device* device, Resource* resource) : Child<Interface, View>(device, resource), whole_(resource) {}
    void STDMETHODCALLTYPE GetResource(ID3D11Resource** out) override { *out = referenced(interfaceOf(whole_.get())); }

private:
    // What the game made the view of; the view itself may be of one plane of it.
    Ref<Resource> whole_;
};

class Srv final : public ViewOf<ID3D11ShaderResourceView1> {
public:
    using ViewOf::ViewOf;
    // [order] says which part each number read is, where the format alone does not.
    HRESULT create(const D3D11_SHADER_RESOURCE_VIEW_DESC1* desc, const VkComponentMapping* order = nullptr);
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    void STDMETHODCALLTYPE GetDesc(D3D11_SHADER_RESOURCE_VIEW_DESC* out) override { memcpy(out, &desc_, sizeof *out); }
    void STDMETHODCALLTYPE GetDesc1(D3D11_SHADER_RESOURCE_VIEW_DESC1* out) override { *out = desc_; }

private:
    D3D11_SHADER_RESOURCE_VIEW_DESC1 desc_ = {};
};

class Uav final : public ViewOf<ID3D11UnorderedAccessView1> {
public:
    using ViewOf::ViewOf;
    HRESULT create(const D3D11_UNORDERED_ACCESS_VIEW_DESC1* desc);
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    void STDMETHODCALLTYPE GetDesc(D3D11_UNORDERED_ACCESS_VIEW_DESC* out) override { memcpy(out, &desc_, sizeof *out); }
    void STDMETHODCALLTYPE GetDesc1(D3D11_UNORDERED_ACCESS_VIEW_DESC1* out) override { *out = desc_; }

    Ref<Buffer> counter;

private:
    D3D11_UNORDERED_ACCESS_VIEW_DESC1 desc_ = {};
};

class Rtv final : public ViewOf<ID3D11RenderTargetView1> {
public:
    using ViewOf::ViewOf;
    HRESULT create(const D3D11_RENDER_TARGET_VIEW_DESC1* desc);
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    void STDMETHODCALLTYPE GetDesc(D3D11_RENDER_TARGET_VIEW_DESC* out) override { memcpy(out, &desc_, sizeof *out); }
    void STDMETHODCALLTYPE GetDesc1(D3D11_RENDER_TARGET_VIEW_DESC1* out) override { *out = desc_; }

    VkExtent2D size = {};

private:
    D3D11_RENDER_TARGET_VIEW_DESC1 desc_ = {};
};

class Dsv final : public ViewOf<ID3D11DepthStencilView> {
public:
    using ViewOf::ViewOf;
    HRESULT create(const D3D11_DEPTH_STENCIL_VIEW_DESC* desc);
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    void STDMETHODCALLTYPE GetDesc(D3D11_DEPTH_STENCIL_VIEW_DESC* out) override { *out = desc_; }

    VkExtent2D size = {};
    bool readOnly = false;

private:
    D3D11_DEPTH_STENCIL_VIEW_DESC desc_ = {};
};

}  // namespace gd
