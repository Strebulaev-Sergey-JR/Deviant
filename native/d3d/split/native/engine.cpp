#include "engine.h"

#include "../../src/device.h"
#include "../../src/d3d10.h"
#include "../../src/log.h"
#include "../../src8/device8.h"
#include "arguments.h"

#include <winternl.h>

namespace gd::split {
namespace {

uint32_t tables[FAMILIES + 1];  // where the methods of each kind of front are, in the game

// ================ Fronts ================

Mutex frontsLock;
std::unordered_map<const IUnknown*, Front*> fronts;

Line* newLine() {
    auto line = static_cast<Line*>(sharedMemory(sizeof(Line)));
    if (line) memset(static_cast<void*>(line), 0, offsetof(Line, words));
    return line;
}

// The one that counts for it.
Front& rootOf(Front& front) {
    Front* f = &front;
    while (f->owner) f = at<Front>(f->owner);
    return *f;
}

// What kind of object it is, by asking it for one after another. Only its own interface is at its address.
Family familyOf(IUnknown* object) {
    static const struct {
        const GUID& id;
        Family family;
    } kinds[] = {
#define X(type, family) {__uuidof(type), Family::family},
        X(ID3D11Buffer, Buffer11) X(ID3D11Texture2D, Flat11) X(ID3D11Texture1D, Line11) X(ID3D11Texture3D, Deep11) X(ID3D11ShaderResourceView, Srv11)
        X(ID3D11RenderTargetView, Rtv11) X(ID3D11DepthStencilView, Dsv11) X(ID3D11UnorderedAccessView, Uav11) X(ID3D11DeviceContext, Context11)
        X(ID3D11Device, Device11) X(ID3D11Multithread, Multithread11) X(ID3DUserDefinedAnnotation, Annotation11) X(IDXGISurface, DxgiSurface11)
        X(IDXGIResource, DxgiResource11) X(IDXGIDevice, DxgiDevice11) X(IDXGIKeyedMutex, KeyedMutex11) X(IDXGISwapChain, SwapChain11)
        X(ID3D11BlendState, Blend11) X(ID3D11DepthStencilState, Depth11) X(ID3D11RasterizerState, Raster11) X(ID3D11SamplerState, Sampler11)
        X(ID3D11Query, Query11) X(ID3D11CommandList, List11) X(ID3D11ClassLinkage, Linkage11) X(ID3D11Fence, Fence11) X(ID3D11DeviceChild, Child11)
        X(IDirect3DTexture9, Flat9) X(IDirect3DCubeTexture9, Cube9) X(IDirect3DVolumeTexture9, Deep9) X(IDirect3DSurface9, Surface9)
        X(IDirect3DVertexBuffer9, Vertices9) X(IDirect3DIndexBuffer9, Indices9) X(IDirect3DDevice9, Device9) X(IDirect3DSwapChain9, SwapChain9)
        X(IDirect3D9, Direct3D9) X(IDirect3DVolume9, Volume9) X(IDirect3DVertexDeclaration9, Declaration9) X(IDirect3DVertexShader9, VertexShader9)
        X(IDirect3DPixelShader9, PixelShader9) X(IDirect3DStateBlock9, StateBlock9) X(IDirect3DQuery9, Query9)
        X(d8::IDirect3DTexture8, Flat8) X(d8::IDirect3DCubeTexture8, Cube8) X(d8::IDirect3DVolumeTexture8, Deep8) X(d8::IDirect3DSurface8, Surface8)
        X(d8::IDirect3DVertexBuffer8, Vertices8) X(d8::IDirect3DIndexBuffer8, Indices8) X(d8::IDirect3DDevice8, Device8)
        X(d8::IDirect3DSwapChain8, SwapChain8) X(d8::IDirect3D8, Direct3D8) X(d8::IDirect3DVolume8, Volume8)
        X(ID3D10Device, Device10) X(ID3D10Buffer, Buffer10) X(ID3D10Texture2D, Flat10) X(ID3D10Texture1D, Line10) X(ID3D10Texture3D, Deep10)
        X(ID3D10ShaderResourceView, Srv10) X(ID3D10RenderTargetView, Rtv10) X(ID3D10DepthStencilView, Dsv10) X(ID3D10BlendState, Blend10)
        X(ID3D10DepthStencilState, Depth10) X(ID3D10RasterizerState, Raster10) X(ID3D10SamplerState, Sampler10) X(ID3D10Query, Query10)
        X(ID3D10DeviceChild, Child10)
#undef X
        {IID_SwapChainMaker, Family::Maker11},
    };
    for (auto& kind : kinds) {
        IUnknown* same = nullptr;
        if (FAILED(object->QueryInterface(kind.id, reinterpret_cast<void**>(&same))) || !same) continue;
        const bool it = same == object;
        same->Release();
        if (it) return kind.family;
    }
    return Family::Count;
}

// The device's first lives as long as the device.
bool isFirst(SwapChain9* chain) {
    Com<IDirect3DSwapChain9> first;
    return SUCCEEDED(chain->device()->GetSwapChain(0, first.put())) && first.get() == chain;
}

template <class T>
IUnknown* containerOf(T* part) {
    IUnknown* whole = nullptr;
    part->GetContainer(__uuidof(IUnknown), reinterpret_cast<void**>(&whole));
    return whole;
}

// What a part lives and is counted with, given with a reference; null for what stands for itself.
IUnknown* wholeOf(IUnknown* object, Family family) {
    switch (family) {
    case Family::Surface9: return referenced(static_cast<Surface9*>(static_cast<IDirect3DSurface9*>(object))->parent());
    case Family::Volume9: return containerOf(static_cast<IDirect3DVolume9*>(object));
    case Family::SwapChain9: {
        auto chain = static_cast<SwapChain9*>(static_cast<IDirect3DSwapChain9*>(object));
        return isFirst(chain) ? referenced<IUnknown>(chain->device()) : nullptr;
    }
    case Family::Surface8: {
        auto surface = static_cast<d8::Surface8*>(static_cast<d8::IDirect3DSurface8*>(object));
        IUnknown* parent = surface->nine->parent();
        if (!parent) return nullptr;
        Com<IDirect3DSwapChain9> chain;
        if (FAILED(parent->QueryInterface(__uuidof(IDirect3DSwapChain9), reinterpret_cast<void**>(chain.put())))) return containerOf(surface);
        // A game of 8 does not get to see the device's first.
        auto own = static_cast<SwapChain9*>(chain.get());
        if (isFirst(own)) return referenced<IUnknown>(d8::deviceOf(own->device()));
        return referenced<IUnknown>(d8::faceOf<d8::SwapChain8>(own));
    }
    case Family::Volume8: return containerOf(static_cast<d8::IDirect3DVolume8*>(object));
    default: return nullptr;
    }
}

// How many bytes there are and whether the game writes them again and again. Those of 8 lie the same.
template <class Desc, class T>
void measure(IUnknown* object, Front& front) {
    Desc desc;
    static_cast<T*>(object)->GetDesc(&desc);
    front.size = desc.Size;
    front.dynamic = (desc.Usage & D3DUSAGE_DYNAMIC) != 0;
}
// Whether the game has said that it uses the device in several threads.
template <class Made, class T>
bool severalThreads(IUnknown* object) {
    Made made;
    static_cast<T*>(object)->GetCreationParameters(&made);
    return made.BehaviorFlags & D3DCREATE_MULTITHREADED;
}

void freeFront(Front& front) {
    Line* line = at<Line>(front.line);
    freeShared(&front);
    if (line && line->fronts.fetch_sub(1) == 1) freeShared(line);
}

// Takes away the front, unless somebody has got it again, and all that live with it.
void letGo(Front& front) {
    std::vector<Front*> gone;
    {
        Guard guard(frontsLock);
        uint32_t refs = front.refs.load();
        while (!front.refs.compare_exchange_weak(refs, refs & ~TO_GO)) {}
        if (refs & ~TO_GO) return;
        gone.push_back(&front);
        for (size_t i = 0; i < gone.size(); i++) {
            fronts.erase(reinterpret_cast<IUnknown*>(gone[i]->object));
            for (uint32_t part = gone[i]->inside; part; part = at<Front>(part)->sibling) gone.push_back(at<Front>(part));
        }
    }
    auto object = reinterpret_cast<IUnknown*>(front.object);
    for (Front* f : gone) freeFront(*f);
    object->Release();
}

// ================ Carrying out ================

using Handler = uint64_t (*)(uint32_t*);

template <class>
struct Handlers;
template <auto... M>
struct Handlers<Methods<M...>> {
    static void put(Handler*& to) { ((*to++ = &Method<M>::run), ...); }
};

const Handler* handlers() {
    static const auto all = [] {
        static Handler made[ALL_METHODS] = {};
        Handler* to = made + OWN_COUNT;
#define X(name, methods, waits) Handlers<methods>::put(to);
        GD_FAMILIES(X)
#undef X
        return made;
    }();
    return all;
}

// Carries out what waits, and then lets go of what nobody holds any more.
void drain(Line& line) {
    uint32_t released;
    {
        const Turn turn(&line);
        // First, since the commands that name these are all there already.
        released = line.released.exchange(0, std::memory_order_acquire);
        const Handler* const all = handlers();
        // A command may have the game asked something, and the game may call from there what leads here
        // again. That carries out the rest and leaves the line empty, as whoever records next takes it to
        // be; what is recorded after that is carried out here. So both are read anew each time.
        while (line.done < line.used.load(std::memory_order_relaxed)) {
            uint32_t* words = line.words + line.done;
            line.done += (words[0] >> 16) + 1;
            all[words[0] & 0xFFFF](words + 1);
        }
        line.done = 0;
        line.used.store(0, std::memory_order_release);
    }
    while (released) {
        Front& front = *at<Front>(released);
        released = front.next;
        letGo(front);
    }
}

// ---- What is no method ----

uint32_t question;   // the variable in the game that holds what answers questions

// Does once all that has to work here before a game may be given objects of the engine's: a device, memory
// that the game can see, a thread of the engine's own, a way back into the game and a surface in a window.
bool tryOut(HWND window) {
    if (!dispatcher()) return false;
    if (!ask(Asked::IsWindow, {addressOf(window)})) return false;

    const HANDLE thread = startThread([](void*) -> DWORD { return 0; }, nullptr, 0);
    if (!thread) return false;
    const bool ran = WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0;
    CloseHandle(thread);
    if (!ran) return false;

    Device* device = nullptr;
    if (FAILED(createDevice(nullptr, 0, nullptr, 0, &device)) || !device) return false;
    bool fine = false;
    if (auto gpu = Gpu::create()) {
        VkBuffer buffer = VK_NULL_HANDLE;
        Memory memory;
        // Refused when it is mapped where the game cannot see it.
        const bool mapped = gpu->createBuffer(64 << 10, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, Use::Upload, buffer, memory) && memory.mapped;
        if (buffer) gpu->vk.DestroyBuffer(gpu->device, buffer, nullptr);
        gpu->release(memory);
        VkWin32SurfaceCreateInfoKHR info = {VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        info.hinstance = GetModuleHandleA(nullptr);
        info.hwnd = window;
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (mapped && gpu->vk.CreateWin32SurfaceKHR(gpu->instance, &info, nullptr, &surface) == VK_SUCCESS) {
            gpu->vk.DestroySurfaceKHR(gpu->instance, surface, nullptr);
            fine = true;
        }
    }
    device->Release();
    return fine;
}

uint64_t connect(uint32_t* words) {
    const Connect& c = *at<Connect>(words[0]);
    if (c.version != VERSION) return 0;
    for (uint32_t i = 0; i <= FAMILIES; i++)
        if (c.methods[i]) tables[i] = c.methods[i];
    question = c.question;
    // Tried once for the whole program, whichever library connects first. A fault leaves it at being tried,
    // which the next one takes for a no.
    enum : int { UNTRIED, TRYING, WORKS, FAILS };
    static std::atomic<int> state = UNTRIED;
    int seen = UNTRIED;
    if (state.compare_exchange_strong(seen, TRYING)) {
        seen = tryOut(at<HWND__>(c.window)) ? WORKS : FAILS;
        state = seen;
    }
    for (int waited = 0; seen == TRYING && waited < 500; waited++) {
        Sleep(10);
        seen = state;
    }
    return seen == WORKS;
}

// The front of a device, for those who get to know it here.
uint64_t create11(uint32_t* words) {
    uint32_t* out = at<uint32_t>(words[3]);
    Device* device = nullptr;
    const HRESULT hr = createDevice(nullptr, words[0], at<const D3D_FEATURE_LEVEL>(words[1]), words[2], out ? &device : nullptr);
    if (device) *out = frontOf(static_cast<ID3D11Device5*>(device), Family::Device11, nullptr);
    return uint32_t(hr);
}

uint64_t create10(uint32_t* words) {
    uint32_t* out = at<uint32_t>(words[2]);
    ID3D10Device* device = nullptr;
    const HRESULT hr = createDevice10(nullptr, words[0], D3D_FEATURE_LEVEL(words[1]), out ? &device : nullptr);
    if (device) *out = frontOf(static_cast<IUnknown*>(device), Family::Device10, nullptr);
    return uint32_t(hr);
}

uint64_t create9(uint32_t* words) { return frontOf(static_cast<IUnknown*>(referenced<IDirect3D9Ex>(new Direct3D9(words[0]))), Family::Direct3D9, nullptr); }

uint64_t create8(uint32_t*) {
    return frontOf(static_cast<IUnknown*>(referenced<d8::IDirect3D8>(d8::faceOf<d8::Direct3D8>(new Direct3D9(false)))), Family::Direct3D8, nullptr);
}

uint64_t letGoOf(uint32_t* words) {
    Front& front = *at<Front>(words[0]);
    if (takesCommands(Family(front.family))) drain(*at<Line>(front.line));
    letGo(front);
    return 0;
}

NTSTATUS WINAPI call(UINT* arguments) {
    const Call& c = *reinterpret_cast<const Call*>(arguments);
    uint32_t* words = at<uint32_t>(c.words);
    uint64_t result = 0;
    switch (c.method) {
    case CONNECT: result = connect(words); break;
    case EMPTY: drain(*at<Line>(words[0])); break;
    case LET_GO_OF: result = letGoOf(words); break;
    case CREATE_11: result = create11(words); break;
    case CREATE_10: result = create10(words); break;
    case CREATE_9: result = create9(words); break;
    case CREATE_8: result = create8(words); break;
    case MEMORY_IN_USE: result = Gpu::taken; break;
    default:
        if (c.method >= ALL_METHODS) return NTSTATUS(0xC000000D);
        const Front& front = *at<Front>(words[0]);
        if (front.line && front.family < FAMILIES && numbers::waits[front.family]) drain(*at<Line>(front.line));
        result = handlers()[c.method](words);
    }
    memcpy(at<void>(c.result), &result, sizeof result);
    return 0;
}

}  // namespace

uint32_t frontOf(IUnknown* object, Family family, Line* line) {
    if (!object) return 0;
    auto known = [&]() -> Front* {
        auto found = fronts.find(object);
        return found == fronts.end() ? nullptr : found->second;
    };
    {
        Guard guard(frontsLock);
        if (Front* front = known()) {
            rootOf(*front).refs.fetch_add(1);
            object->Release();
            return addressOf(front);
        }
    }
    if (family == Family::Count) family = familyOf(object);
    if (family == Family::Count || !tables[uint32_t(family)]) {
        GD_LOG_SOME("a game got to an object that it has no front for (%u)", uint32_t(family));
        object->Release();
        return 0;
    }
    // The reference to the part becomes one to the whole.
    Front* whole = nullptr;
    if (IUnknown* parent = wholeOf(object, family)) whole = at<Front>(frontOf(parent, Family::Count, line));

    auto front = static_cast<Front*>(sharedMemory(sizeof(Front)));
    if (!front) return 0;
    memset(static_cast<void*>(front), 0, sizeof(Front));
    uint32_t kind = uint32_t(family);
    if (family == Family::Direct3D9 || family == Family::Direct3D8) line = nullptr;
    else if (!line) line = newLine();
    if (family == Family::Context11 && static_cast<ID3D11DeviceContext*>(object)->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED) kind = RECORDS;
    if (family == Family::Buffer11) {
        D3D11_BUFFER_DESC desc;
        static_cast<ID3D11Buffer*>(object)->GetDesc(&desc);
        front->size = desc.ByteWidth;
        front->dynamic = desc.Usage == D3D11_USAGE_DYNAMIC;
    }
    if (family == Family::Buffer10) {
        D3D10_BUFFER_DESC desc;
        static_cast<ID3D10Buffer*>(object)->GetDesc(&desc);
        front->size = desc.ByteWidth;
    }
    if (family == Family::Vertices9) measure<D3DVERTEXBUFFER_DESC, IDirect3DVertexBuffer9>(object, *front);
    if (family == Family::Indices9) measure<D3DINDEXBUFFER_DESC, IDirect3DIndexBuffer9>(object, *front);
    if (family == Family::Vertices8) measure<d8::D3DVERTEXBUFFER_DESC, d8::IDirect3DVertexBuffer8>(object, *front);
    if (family == Family::Indices8) measure<d8::D3DINDEXBUFFER_DESC, d8::IDirect3DIndexBuffer8>(object, *front);
    // Unlike the context of 11, a device of 10 may be used by several threads unless told otherwise.
    if (family == Family::Device10 && !line->fronts)
        line->guarded = !(static_cast<ID3D10Device*>(object)->GetCreationFlags() & D3D10_CREATE_DEVICE_SINGLETHREADED);
    if (family == Family::Device9 && !line->fronts) line->guarded = severalThreads<D3DDEVICE_CREATION_PARAMETERS, IDirect3DDevice9>(object);
    if (family == Family::Device8 && !line->fronts) line->guarded = severalThreads<d8::D3DDEVICE_CREATION_PARAMETERS, d8::IDirect3DDevice8>(object);
    front->methods = tables[kind];
    front->object = reinterpret_cast<uint64_t>(object);
    front->line = addressOf(line);
    front->family = uint16_t(kind);

    Guard guard(frontsLock);
    if (Front* other = known()) {
        // Another thread has been faster. The whole has been counted for already.
        if (!whole) rootOf(*other).refs.fetch_add(1);
        object->Release();
        freeShared(front);
        return addressOf(other);
    }
    if (whole) {
        front->owner = addressOf(whole);
        front->sibling = std::exchange(whole->inside, addressOf(front));
        object->Release();
    } else {
        front->refs = 1;
    }
    if (line) line->fronts.fetch_add(1);
    fronts[object] = front;
    return addressOf(front);
}

// ================ Questions ================

namespace {

// Windows runs functions of a program for its own ends, such as those of windows, and finds them in a table
// by their number. This one is not in the table, but there is a number that leads to it.
uint32_t numberOf(uint32_t variable) {
    static const uint32_t* table = [] {
        ULONG_PTR process = 0;
        NtQueryInformationProcess(GetCurrentProcess(), ProcessWow64Information, &process, sizeof process, nullptr);
        constexpr uint32_t CALLBACKS = 0x2C;
        return at<const uint32_t>(uint32_t(process) + CALLBACKS);
    }();
    return (variable - *table) / 4;
}

}  // namespace

void* dispatcher() {
    static void* const found = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"wow64.dll"), "Wow64KiUserCallbackDispatcher"));
    return found;
}

void askThere(uint32_t it) {
    using Dispatch = NTSTATUS(WINAPI*)(ULONG, void*, ULONG, void**, ULONG*);
    const auto dispatch = reinterpret_cast<Dispatch>(dispatcher());
    void* nothing = nullptr;
    ULONG size = 0;
    if (dispatch) dispatch(numberOf(question), &it, sizeof it, &nothing, &size);
}

uint32_t ask(Asked function, std::initializer_list<uint32_t> arguments) {
    if (isOwn()) return 0;
    auto q = static_cast<Question*>(sharedMemory(sizeof(Question)));
    if (!q) return 0;
    *q = {uint32_t(function), uint32_t(arguments.size()), {}, 0};
    std::copy(arguments.begin(), arguments.end(), q->arguments);
    askThere(addressOf(q));
    const uint32_t answer = q->answer;
    freeShared(q);
    return answer;
}

}  // namespace gd::split

// ================ What wow64.dll looks for ================

struct Table {
    ULONG_PTR* functions;
    ULONG_PTR* counters;
    ULONG_PTR count;
    BYTE* arguments;
};

static NTSTATUS(WINAPI* functions[])(UINT*) = {gd::split::call};

extern "C" __declspec(dllexport) Table sdwhd3dnative = {reinterpret_cast<ULONG_PTR*>(functions), nullptr, 1, nullptr};
