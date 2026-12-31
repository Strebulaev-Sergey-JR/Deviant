// The game's half: what a 32-bit game calls. Most calls cross over to the engine at once. Those that only
// set something or draw wait in a line until there are many, since each crossing costs more than they do.
#pragma once
#include "../wire.h"

#include <bit>
#include <type_traits>

namespace gd::split {

// Whether there is an engine to cross over to: not on another kind of processor, nor where Windows does not
// know of it. Everything is done in the game then, as for a game of 64 bits.
bool connected();

HRESULT createDevice10(IDXGIAdapter* adapter, UINT flags, D3D_FEATURE_LEVEL level, ID3D10Device** out);
// The methods of 10 are in d3d11.dll only, beside those of 11.
void fillTables10(uint32_t (&tables)[FAMILIES + 1]);
HRESULT createDevice11(IDXGIAdapter* adapter, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count, ID3D11Device** out);
IDirect3D9Ex* create9(bool extended);
d8::IDirect3D8* create8();
uint64_t memoryInUse();

// Has the engine do it, and gives what it has answered.
uint64_t cross(uint32_t method, const uint32_t* words);

// ---- The numbers of methods ----

template <Family F>
struct Of;
#define X(name, methods, waits)     \
    template <>                     \
    struct Of<Family::name> {       \
        using Type = methods;       \
    };
GD_FAMILIES(X)
#undef X

template <auto M>
struct Tag;
// Some headers say of their methods that they throw nothing, which would make them others than those meant.
template <class T, class R, class... A>
consteval auto plain(R (STDMETHODCALLTYPE T::*method)(A...)) {
    return method;
}
template <auto M, auto... All>
consteval uint32_t placeIn(Methods<All...>) {
    uint32_t place = 0;
    bool found = false;
    ((found = found || std::is_same_v<Tag<plain(M)>, Tag<plain(All)>>, place += !found), ...);
    return found ? place : ~0u;
}
template <Family F, auto M>
constexpr uint32_t PLACE = placeIn<M>(typename Of<F>::Type{});
template <Family F, auto M>
constexpr uint32_t NUMBER = [] {
    static_assert(PLACE<F, M> != ~0u);
    return firstOf(F) + PLACE<F, M>;
}();

// ---- Arguments ----

// What an argument points to, so that it can go into the line with it.
struct Data {
    const void* from;
    uint32_t bytes;
};

template <class T>
uint32_t wordOf(T value) {
    static_assert(sizeof(T) <= 4);
    if constexpr (std::is_pointer_v<T>) return addressOf(value);
    else if constexpr (std::is_same_v<T, float>) return std::bit_cast<uint32_t>(value);
    else return static_cast<uint32_t>(value);
}

template <class R>
R resultOf(uint64_t value) {
    if constexpr (std::is_void_v<R>) return;
    else if constexpr (std::is_same_v<R, float>) return std::bit_cast<float>(uint32_t(value));
    else if constexpr (std::is_pointer_v<R>) return at<std::remove_pointer_t<R>>(uint32_t(value));
    else return static_cast<R>(value);
}

// ---- Calling at once ----

template <Family F, auto M, class... A>
uint64_t now(Front* self, A... a) {
    const uint32_t words[] = {addressOf(self), wordOf(a)...};
    return cross(NUMBER<F, M>, words);
}

// ---- Waiting in the line ----

constexpr uint32_t wordsOf(uint32_t bytes) { return (bytes + 3) / 4; }
template <class T>
uint32_t moreFor(const T& a) {
    if constexpr (std::is_same_v<T, Data>) return a.from ? wordsOf(a.bytes) : 0;
    else return 0;
}
template <class T>
uint32_t placed(const T& a, uint32_t*& more) {
    if constexpr (std::is_same_v<T, Data>) {
        if (!a.from) return 0;
        uint32_t* to = more;
        more += wordsOf(a.bytes);
        memcpy(to, a.from, a.bytes);
        return addressOf(to);
    } else {
        return wordOf(a);
    }
}
// What an argument may point to at most to go into the line.
constexpr uint32_t MOST_BYTES = 12 << 10;

void empty(Line& line);

template <Family F, auto M, class... A>
void later(Front* self, A... a) {
    Line& line = *at<Line>(self->line);
    const Turn turn(&line);
    const uint32_t words = 1 + sizeof...(A) + (moreFor(a) + ... + 0);
    uint32_t used = line.used.load(std::memory_order_relaxed);
    if (used + 1 + words > LINE_WORDS) {
        empty(line);
        used = 0;
    }
    uint32_t* to = line.words + used;
    uint32_t* more = to + 2 + sizeof...(A);
    *to++ = NUMBER<F, M> | words << 16;
    *to++ = addressOf(self);
    ((*to++ = placed(a, more)), ...);
    line.used.store(used + 1 + words, std::memory_order_relaxed);
}

// ---- Tables of methods ----

template <class R>
constexpr R NOT_THERE = [] {
    if constexpr (std::is_same_v<R, HRESULT>) return HRESULT(E_NOTIMPL);
    else return R{};
}();

// A method as the game sees it: self on the stack, and then its arguments.
template <Family F, auto M>
struct Plain;
template <Family F, class R, class T, class... A, R (STDMETHODCALLTYPE T::*M)(A...)>
struct Plain<F, M> {
    using Type = R(STDMETHODCALLTYPE*)(Front*, A...);
    static constexpr bool FITS = WIDE<M> || ((std::is_reference_v<A> || sizeof(A) <= 4) && ...);
    static R STDMETHODCALLTYPE atOnce(Front* self, A... a) {
        if constexpr (!FITS) {
            if constexpr (!std::is_void_v<R>) return NOT_THERE<R>;
        } else {
            uint32_t words[1 + (0 + ... + wordsIn<A>())] = {addressOf(self)}, *to = words + 1;
            (put<A>(to, a), ...);
            return resultOf<R>(cross(NUMBER<F, M>, words));
        }
    }
    static R STDMETHODCALLTYPE waits(Front* self, A... a) {
        later<F, M>(self, a...);
        if constexpr (!std::is_void_v<R>) return R{};
    }

private:
    template <class X>
    static constexpr size_t wordsIn() {
        return std::is_reference_v<X> || sizeof(X) <= 4 ? 1 : 2;
    }
    template <class X>
    static void put(uint32_t*& to, X value) {
        if constexpr (std::is_reference_v<X>) {
            *to++ = addressOf(&value);
        } else if constexpr (wordsIn<X>() == 2) {
            memcpy(to, &value, 8);
            to += 2;
        } else {
            *to++ = wordOf(value);
        }
    }
};

// Set when a list of methods is not in the order of its interface, as the game would then call other ones
// than it means. Nothing crosses over in that case.
inline bool misplaced = false;

// Where a method stands in the game's table, which a pointer to a virtual one tells on this processor.
template <class M>
uint32_t slotOf(M method) {
    struct {
        uintptr_t offset;
        ptrdiff_t adjustment;
    } parts;
    static_assert(sizeof method == sizeof parts);
    memcpy(&parts, &method, sizeof parts);
    return uint32_t((parts.offset - 1) / sizeof(void*));
}

class Table {
public:
    template <Family F>
    void fill() {
        fill<F>(typename Of<F>::Type{});
        common<F>();
    }
    // Puts another function in the place of a method.
    template <Family F, auto M>
    void put(typename Plain<F, M>::Type function) { methods_[PLACE<F, M>] = reinterpret_cast<void*>(function); }
    template <Family F, auto... M>
    void wait() { (put<F, M>(&Plain<F, M>::waits), ...); }
    operator uint32_t() const { return addressOf(methods_); }

private:
    template <Family F, auto... M>
    void fill(Methods<M...>) {
        static_assert(sizeof...(M) <= std::extent_v<decltype(methods_)>);
        uint32_t i = 0;
        ((misplaced |= slotOf(M) != i, methods_[i++] = reinterpret_cast<void*>(&Plain<F, M>::atOnce)), ...);
    }
    template <Family F>
    void common();
    void* methods_[200] = {};
};

ULONG STDMETHODCALLTYPE hold(Front* self);
ULONG STDMETHODCALLTYPE release(Front* self);
template <Family F>
void Table::common() {
    put<F, HOLD>(&hold);
    put<F, LET_GO>(&release);
}

// Each library has the methods of its own version of Direct3D.
void fillTables(uint32_t (&tables)[FAMILIES + 1]);

// ---- What the game keeps with an object ----

// Objects of the game's own can only be held here. They go when the game lets go of the object they are
// kept with.
void keep(Front* self, REFGUID name, IUnknown* object);
IUnknown* kept(Front* self, REFGUID name);

}  // namespace gd::split
