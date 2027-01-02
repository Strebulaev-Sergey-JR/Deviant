// The arguments of a call, as the game's half has written them down, turned into what the engine takes.
// The kinds of argument say by themselves what has to be done with them.
#pragma once
#include "engine.h"

#include <algorithm>
#include <bit>
#include <tuple>
#include <type_traits>
#include <vector>

namespace gd::split {

struct Reading {
    const uint32_t* at;            // the next word
    Line* line;                    // of the front that is called
    uint32_t last = 0;             // the word before
    const GUID* named = nullptr;   // the interface that was asked for
    bool lost = false;             // whether the engine gave something away that there is no front for
    bool wide = false;             // whether what is of 64 bits here is so for the game too
    uint32_t next() { return last = *at++; }
};

template <class T>
concept Interface = std::is_base_of_v<IUnknown, std::remove_const_t<T>>;
// Of these there are only the names; the window or whatever it is belongs to the system.
template <class T>
concept Handle = std::is_same_v<T, HWND> || std::is_same_v<T, HDC> || std::is_same_v<T, HMONITOR>;

template <class T>
T handleOf(uint32_t word) {
    return reinterpret_cast<T>(static_cast<intptr_t>(static_cast<int32_t>(word)));
}

// ---- Structures with addresses in them, which look different on the two sides ----

template <class T>
struct Shape;

template <>
struct Shape<D3D11_MAPPED_SUBRESOURCE> {
    struct Small {
        uint32_t data, row, depth;
    };
    static void write(const D3D11_MAPPED_SUBRESOURCE& from, Small& to) { to = {addressOf(from.pData), from.RowPitch, from.DepthPitch}; }
};
template <>
struct Shape<DXGI_MAPPED_RECT> {
    struct Small {
        int32_t pitch;
        uint32_t bits;
    };
    static void write(const DXGI_MAPPED_RECT& from, Small& to) { to = {from.Pitch, addressOf(from.pBits)}; }
};

// Those of Direct3D 8 and 9 are alike.
template <class T>
struct Rows {
    struct Small {
        int32_t pitch;
        uint32_t bits;
    };
    static void write(const T& from, Small& to) { to = {from.Pitch, addressOf(from.pBits)}; }
};
template <>
struct Shape<D3DLOCKED_RECT> : Rows<D3DLOCKED_RECT> {};
template <>
struct Shape<d8::D3DLOCKED_RECT> : Rows<d8::D3DLOCKED_RECT> {};

template <class T>
struct Slices {
    struct Small {
        int32_t row, slice;
        uint32_t bits;
    };
    static void write(const T& from, Small& to) { to = {from.RowPitch, from.SlicePitch, addressOf(from.pBits)}; }
};
template <>
struct Shape<D3DLOCKED_BOX> : Slices<D3DLOCKED_BOX> {};
template <>
struct Shape<d8::D3DLOCKED_BOX> : Slices<d8::D3DLOCKED_BOX> {};

template <class T, size_t BEFORE>
struct Presented {
    struct Small {
        uint32_t before[BEFORE], window, after[6];
    };
    static void read(const Small& from, T& to) {
        static_assert(offsetof(T, SwapEffect) == 4 * (BEFORE - 1) && sizeof(T) - offsetof(T, Windowed) == 24);
        memcpy(&to, from.before, sizeof from.before);
        to.hDeviceWindow = handleOf<HWND>(from.window);
        memcpy(&to.Windowed, from.after, sizeof from.after);
    }
    static void write(const T& from, Small& to) {
        memcpy(to.before, &from, sizeof to.before);
        to.window = addressOf(from.hDeviceWindow);
        memcpy(to.after, &from.Windowed, sizeof to.after);
    }
};
template <>
struct Shape<D3DPRESENT_PARAMETERS> : Presented<D3DPRESENT_PARAMETERS, 7> {};
template <>
struct Shape<d8::D3DPRESENT_PARAMETERS> : Presented<d8::D3DPRESENT_PARAMETERS, 6> {};

template <class T>
struct Made {
    struct Small {
        uint32_t adapter, type, window, flags;
    };
    static void write(const T& from, Small& to) {
        to = {from.AdapterOrdinal, uint32_t(from.DeviceType), addressOf(from.hFocusWindow), uint32_t(from.BehaviorFlags)};
    }
};
template <>
struct Shape<D3DDEVICE_CREATION_PARAMETERS> : Made<D3DDEVICE_CREATION_PARAMETERS> {};
template <>
struct Shape<d8::D3DDEVICE_CREATION_PARAMETERS> : Made<d8::D3DDEVICE_CREATION_PARAMETERS> {};

// The same but for four bytes at the end that only round it up.
template <class T, size_t WORDS>
struct Named {
    struct Small {
        uint32_t words[WORDS];
    };
    static void write(const T& from, Small& to) {
        static_assert(offsetof(T, WHQLLevel) == sizeof(Small) - 4);
        memcpy(&to, &from, sizeof to);
    }
};
template <>
struct Shape<D3DADAPTER_IDENTIFIER9> : Named<D3DADAPTER_IDENTIFIER9, 275> {};
template <>
struct Shape<d8::D3DADAPTER_IDENTIFIER8> : Named<d8::D3DADAPTER_IDENTIFIER8, 267> {};

template <>
struct Shape<D3DPRESENTSTATS> {
    struct Small {
        uint32_t counts[3], times[4];
    };
    static void write(const D3DPRESENTSTATS& from, Small& to) {
        to.counts[0] = from.PresentCount;
        to.counts[1] = from.PresentRefreshCount;
        to.counts[2] = from.SyncRefreshCount;
        memcpy(&to.times[0], &from.SyncQPCTime, 8);
        memcpy(&to.times[2], &from.SyncGPUTime, 8);
    }
};
template <>
struct Shape<DXGI_SWAP_CHAIN_DESC> {
    struct Small {
        uint32_t before[11], window, after[3];
    };
    static_assert(offsetof(DXGI_SWAP_CHAIN_DESC, BufferCount) == 40 && sizeof(DXGI_SWAP_CHAIN_DESC) - offsetof(DXGI_SWAP_CHAIN_DESC, Windowed) == 16);
    static void write(const DXGI_SWAP_CHAIN_DESC& from, Small& to) {
        memcpy(to.before, &from, sizeof to.before);
        to.window = addressOf(from.OutputWindow);
        memcpy(to.after, &from.Windowed, sizeof to.after);
    }
};

template <class T>
concept Shaped = requires { typename Shape<T>::Small; };

template <>
struct Shape<D3D10_MAPPED_TEXTURE2D> {
    struct Small {
        uint32_t data, row;
    };
    static void write(const D3D10_MAPPED_TEXTURE2D& from, Small& to) { to = {addressOf(from.pData), from.RowPitch}; }
};
template <>
struct Shape<D3D10_MAPPED_TEXTURE3D> {
    struct Small {
        uint32_t data, row, depth;
    };
    static void write(const D3D10_MAPPED_TEXTURE3D& from, Small& to) { to = {addressOf(from.pData), from.RowPitch, from.DepthPitch}; }
};

// ---- One argument of the kind T, after one of the kind Before, of a method that returns R ----

// Numbers, and names of things.
template <class T, class Before, class R>
struct Argument {
    explicit Argument(Reading& r) {
        const uint32_t word = r.next();
        if constexpr (std::is_integral_v<T> && sizeof(T) == 8)
            if (r.wide) {
                value = word | static_cast<T>(r.next()) << 32;
                return;
            }
        if constexpr (Handle<T>) value = handleOf<T>(word);
        else if constexpr (std::is_same_v<T, float>) value = std::bit_cast<float>(word);
        else if constexpr (std::is_pointer_v<T>) value = at<std::remove_pointer_t<T>>(word);
        else value = static_cast<T>(word);
    }
    T get() { return value; }
    void done() {}
    T value;
};

template <class Before, class R>
struct Argument<const GUID&, Before, R> {
    explicit Argument(Reading& r) : value(r.named = at<const GUID>(r.next())) {}
    const GUID& get() { return *value; }
    void done() {}
    const GUID* value;
};

// Nobody asks for these, and the addresses in them are of no use here.
template <class T, class Before, class R>
struct Nothing {
    explicit Nothing(Reading& r) { r.next(); }
    T get() { return nullptr; }
    void done() {}
};
template <class Before, class R>
struct Argument<const SECURITY_ATTRIBUTES*, Before, R> : Nothing<const SECURITY_ATTRIBUTES*, Before, R> {
    using Nothing<const SECURITY_ATTRIBUTES*, Before, R>::Nothing;
};
template <class Before, class R>
struct Argument<const DXGI_SHARED_RESOURCE*, Before, R> : Nothing<const DXGI_SHARED_RESOURCE*, Before, R> {
    using Nothing<const DXGI_SHARED_RESOURCE*, Before, R>::Nothing;
};
template <class Before, class R>
struct Argument<const DXGI_PRESENT_PARAMETERS*, Before, R> : Nothing<const DXGI_PRESENT_PARAMETERS*, Before, R> {
    using Nothing<const DXGI_PRESENT_PARAMETERS*, Before, R>::Nothing;
};
template <class Before, class R>
struct Argument<ID3D11ClassInstance* const*, Before, R> : Nothing<ID3D11ClassInstance* const*, Before, R> {
    using Nothing<ID3D11ClassInstance* const*, Before, R>::Nothing;
};
template <class Before, class R>
struct Argument<ID3D11ClassInstance**, Before, R> : Nothing<ID3D11ClassInstance**, Before, R> {
    using Nothing<ID3D11ClassInstance**, Before, R>::Nothing;
};

// An object of the engine's.
template <Interface I, class Before, class R>
struct Argument<I*, Before, R> {
    explicit Argument(Reading& r) {
        const uint32_t word = r.next();
        value = word ? reinterpret_cast<I*>(at<Front>(word)->object) : nullptr;
    }
    I* get() { return value; }
    void done() {}
    I* value;
};

// Several, whose number comes before them.
constexpr uint32_t MOST = 128;
template <Interface I, class Before, class R>
struct Argument<I* const*, Before, R> {
    explicit Argument(Reading& r) {
        const uint32_t count = r.last, word = r.next();
        if (!word || count > MOST) return;
        const uint32_t* from = at<const uint32_t>(word);
        for (uint32_t i = 0; i < count; i++) values[i] = from[i] ? reinterpret_cast<I*>(at<Front>(from[i])->object) : nullptr;
        given = values;
    }
    I* const* get() { return given; }
    void done() {}
    I** given = nullptr;
    I* values[MOST];
};

// One that the engine gives away. Methods that return nothing give several, whose number comes before.
template <Interface I, class Before, class R>
struct Argument<I**, Before, R> {
    static constexpr bool SEVERAL = std::is_void_v<R> && std::is_same_v<Before, UINT>;
    explicit Argument(Reading& r) : reading(r), count(SEVERAL ? std::min(r.last, MOST) : 1), to(at<uint32_t>(r.next())) {}
    I** get() { return to ? values : nullptr; }
    void done() {
        for (uint32_t i = 0; to && i < count; i++) {
            to[i] = frontOf(values[i], reading.line);
            reading.lost |= values[i] && !to[i];
        }
    }
    Reading& reading;
    uint32_t count;
    uint32_t* to;
    I* values[SEVERAL ? MOST : 1] = {};
};

// One whose interface was named; or an address, or a handle, which may be read as well.
template <class Before, class R>
struct Argument<void**, Before, R> {
    explicit Argument(Reading& r) : reading(r), object(r.named), to(at<uint32_t>(r.next())) {
        if (to && !object) value = at<void>(*to);
    }
    void** get() { return to ? &value : nullptr; }
    void done() {
        if (!to) return;
        *to = object ? frontOf(static_cast<IUnknown*>(value), reading.line) : addressOf(value);
        reading.lost |= value && !*to;
    }
    Reading& reading;
    bool object;
    uint32_t* to;
    void* value = nullptr;
};
template <class Before, class R>
struct Argument<BYTE**, Before, R> {
    explicit Argument(Reading& r) : to(at<uint32_t>(r.next())) {}
    BYTE** get() { return to ? &value : nullptr; }
    void done() {
        if (to) *to = addressOf(value);
    }
    uint32_t* to;
    BYTE* value = nullptr;
};
template <Handle T, class Before, class R>
struct Argument<T*, Before, R> {
    explicit Argument(Reading& r) : to(at<uint32_t>(r.next())) {}
    T* get() { return to ? &value : nullptr; }
    void done() {
        if (to) *to = addressOf(value);
    }
    uint32_t* to;
    T value = nullptr;
};

template <Shaped T, class Before, class R>
struct Argument<T*, Before, R> {
    using Small = typename Shape<T>::Small;
    explicit Argument(Reading& r) : to(at<Small>(r.next())) {
        if constexpr (requires { &Shape<T>::read; })
            if (to) Shape<T>::read(*to, value);
    }
    T* get() { return to ? &value : nullptr; }
    void done() {
        if (to) Shape<T>::write(value, *to);
    }
    Small* to;
    T value = {};
};

// ---- What textures begin with ----

inline uint32_t levels(uint32_t given, uint32_t width, uint32_t height, uint32_t depth) {
    if (given) return given;
    return uint32_t(std::bit_width(std::max({width, height, depth, 1u})));
}
inline uint32_t parts(const D3D11_BUFFER_DESC&) { return 1; }
inline uint32_t parts(const D3D11_TEXTURE1D_DESC& d) { return levels(d.MipLevels, d.Width, 1, 1) * d.ArraySize; }
inline uint32_t parts(const D3D11_TEXTURE2D_DESC& d) { return levels(d.MipLevels, d.Width, d.Height, 1) * d.ArraySize; }
inline uint32_t parts(const D3D11_TEXTURE2D_DESC1& d) { return levels(d.MipLevels, d.Width, d.Height, 1) * d.ArraySize; }
inline uint32_t parts(const D3D11_TEXTURE3D_DESC& d) { return levels(d.MipLevels, d.Width, d.Height, d.Depth); }
inline uint32_t parts(const D3D11_TEXTURE3D_DESC1& d) { return levels(d.MipLevels, d.Width, d.Height, d.Depth); }

inline uint32_t parts(const D3D10_BUFFER_DESC&) { return 1; }
inline uint32_t parts(const D3D10_TEXTURE1D_DESC& d) { return levels(d.MipLevels, d.Width, 1, 1) * d.ArraySize; }
inline uint32_t parts(const D3D10_TEXTURE2D_DESC& d) { return levels(d.MipLevels, d.Width, d.Height, 1) * d.ArraySize; }
inline uint32_t parts(const D3D10_TEXTURE3D_DESC& d) { return levels(d.MipLevels, d.Width, d.Height, d.Depth); }

template <class Desc, class R>
struct Argument<const D3D11_SUBRESOURCE_DATA*, const Desc*, R> {
    struct Small {
        uint32_t data, row, slice;
    };
    explicit Argument(Reading& r) {
        const uint32_t what = r.last, word = r.next();
        if (!what || !word) return;
        // More than any texture may have cannot be meant.
        const uint32_t count = std::min(parts(*at<const Desc>(what)), 2048u * 15);
        const Small* from = at<const Small>(word);
        for (uint32_t i = 0; i < count; i++) values.push_back({at<void>(from[i].data), from[i].row, from[i].slice});
    }
    const D3D11_SUBRESOURCE_DATA* get() { return values.empty() ? nullptr : values.data(); }
    void done() {}
    std::vector<D3D11_SUBRESOURCE_DATA> values;
};

template <class Desc, class R>
struct Argument<const D3D10_SUBRESOURCE_DATA*, const Desc*, R> {
    struct Small {
        uint32_t data, row, slice;
    };
    explicit Argument(Reading& r) {
        const uint32_t what = r.last, word = r.next();
        if (!what || !word) return;
        // More than any texture may have cannot be meant.
        const uint32_t count = std::min(parts(*at<const Desc>(what)), 2048u * 15);
        const Small* from = at<const Small>(word);
        for (uint32_t i = 0; i < count; i++) values.push_back({at<void>(from[i].data), from[i].row, from[i].slice});
    }
    const D3D10_SUBRESOURCE_DATA* get() { return values.empty() ? nullptr : values.data(); }
    void done() {}
    std::vector<D3D10_SUBRESOURCE_DATA> values;
};

// ---- Lists whose length comes after them ----

template <class Before, class R>
struct Argument<const D3D11_INPUT_ELEMENT_DESC*, Before, R> {
    explicit Argument(Reading& r) {
        const uint32_t word = r.next(), count = *r.at;
        const uint32_t* from = at<const uint32_t>(word);
        for (uint32_t i = 0; word && i < count; i++, from += 7)
            values.push_back({at<const char>(from[0]), from[1], DXGI_FORMAT(from[2]), from[3], from[4], D3D11_INPUT_CLASSIFICATION(from[5]), from[6]});
    }
    const D3D11_INPUT_ELEMENT_DESC* get() { return values.empty() ? nullptr : values.data(); }
    void done() {}
    std::vector<D3D11_INPUT_ELEMENT_DESC> values;
};
template <class Before, class R>
struct Argument<const D3D11_SO_DECLARATION_ENTRY*, Before, R> {
    explicit Argument(Reading& r) {
        const uint32_t word = r.next(), count = *r.at;
        const uint32_t* from = at<const uint32_t>(word);
        for (uint32_t i = 0; word && i < count; i++, from += 4) {
            D3D11_SO_DECLARATION_ENTRY e = {from[0], at<const char>(from[1]), from[2], 0, 0, 0};
            memcpy(&e.StartComponent, from + 3, 3);
            values.push_back(e);
        }
    }
    const D3D11_SO_DECLARATION_ENTRY* get() { return values.empty() ? nullptr : values.data(); }
    void done() {}
    std::vector<D3D11_SO_DECLARATION_ENTRY> values;
};

template <class Before, class R>
struct Argument<const D3D10_INPUT_ELEMENT_DESC*, Before, R> {
    explicit Argument(Reading& r) {
        const uint32_t word = r.next(), count = *r.at;
        const uint32_t* from = at<const uint32_t>(word);
        for (uint32_t i = 0; word && i < count; i++, from += 7)
            values.push_back({at<const char>(from[0]), from[1], DXGI_FORMAT(from[2]), from[3], from[4], D3D10_INPUT_CLASSIFICATION(from[5]), from[6]});
    }
    const D3D10_INPUT_ELEMENT_DESC* get() { return values.empty() ? nullptr : values.data(); }
    void done() {}
    std::vector<D3D10_INPUT_ELEMENT_DESC> values;
};
template <class Before, class R>
struct Argument<const D3D10_SO_DECLARATION_ENTRY*, Before, R> {
    explicit Argument(Reading& r) {
        const uint32_t word = r.next(), count = *r.at;
        const uint32_t* from = at<const uint32_t>(word);
        for (uint32_t i = 0; word && i < count; i++, from += 3) {
            D3D10_SO_DECLARATION_ENTRY e = {at<const char>(from[0]), from[1], 0, 0, 0};
            memcpy(&e.StartComponent, from + 2, 3);
            values.push_back(e);
        }
    }
    const D3D10_SO_DECLARATION_ENTRY* get() { return values.empty() ? nullptr : values.data(); }
    void done() {}
    std::vector<D3D10_SO_DECLARATION_ENTRY> values;
};

// ---- A whole call ----

template <class R>
uint64_t wordsOf(R result) {
    if constexpr (std::is_pointer_v<R>) return addressOf(result);
    else if constexpr (std::is_same_v<R, float>) return std::bit_cast<uint32_t>(result);
    else if constexpr (std::is_integral_v<R> && sizeof(R) == 8) return static_cast<uint64_t>(result);
    else return static_cast<uint32_t>(result);
}

template <auto M>
struct Method;
template <class R, class T, class... A, R (STDMETHODCALLTYPE T::*M)(A...)>
struct Method<M> {
    static uint64_t run(uint32_t* words) {
        const Front* self = at<Front>(words[0]);
        Reading reading = {.at = words + 1, .line = at<Line>(self->line), .wide = WIDE<M>};
        return step(reinterpret_cast<T*>(self->object), reading);
    }

private:
    using All = std::tuple<void, A...>;
    // Reads one after another and calls the method once there are all.
    template <class... Read>
    static uint64_t step(T* object, Reading& reading, Read&... read) {
        constexpr size_t I = sizeof...(Read);
        if constexpr (I < sizeof...(A)) {
            Argument<std::tuple_element_t<I + 1, All>, std::tuple_element_t<I, All>, R> next(reading);
            return step(object, reading, read..., next);
        } else if constexpr (std::is_void_v<R>) {
            (object->*M)(read.get()...);
            (read.done(), ...);
            return 0;
        } else {
            const R result = (object->*M)(read.get()...);
            (read.done(), ...);
            if constexpr (std::is_same_v<R, HRESULT>)
                if (reading.lost) return uint32_t(E_NOINTERFACE);
            return wordsOf(result);
        }
    }
};

}  // namespace gd::split
