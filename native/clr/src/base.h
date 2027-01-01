// What every part uses: short names, memory that lives as long as the engine, small tables.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace clr {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i8 = int8_t;
using i16 = int16_t;
using i32 = int32_t;
using i64 = int64_t;
using char16 = char16_t;
using uptr = uintptr_t;                  // a number as wide as an address
using iptr = intptr_t;

// 32-bit games (PE, i686) get an engine of their own with a simple backend for x86; see backend.h.
#if defined(__i386__)
#define CLR_X86 1
#else
#define CLR_X86 0
#endif
// What is in front of the fields of every object: the table and the word of its lock.
constexpr u32 HEADER = 2 * sizeof(void*);

template <class T> struct Span {
    T* data = nullptr;
    u32 count = 0;
    T& operator[](size_t n) const { return data[n]; }
    T* begin() const { return data; }
    T* end() const { return data + count; }
    explicit operator bool() const { return count != 0; }
};

inline uintptr_t alignUp(uintptr_t value, uintptr_t to) { return (value + to - 1) & ~(to - 1); }

// Memory given out in order and given back all at once.
class Arena {
public:
    Arena() = default;
    Arena(const Arena&) = delete;
    ~Arena() { clear(); }
    void* take(size_t size, size_t align = 8);
    template <class T> T* make() { return new (take(sizeof(T), alignof(T))) T(); }
    template <class T> T* array(size_t count) {
        T* const all = static_cast<T*>(take(sizeof(T) * count, alignof(T)));
        memset(static_cast<void*>(all), 0, sizeof(T) * count);
        return all;
    }
    template <class T> Span<T> copy(const std::vector<T>& from) {
        Span<T> to{array<T>(from.size()), u32(from.size())};
        for (size_t n = 0; n < from.size(); n++) to.data[n] = from[n];
        return to;
    }
    const char* text(std::string_view from) {
        char* const to = static_cast<char*>(take(from.size() + 1, 1));
        memcpy(to, from.data(), from.size());
        to[from.size()] = 0;
        return to;
    }
    void clear();
    size_t used() const { return used_; }

private:
    struct Chunk { Chunk* next; size_t size; };
    Chunk* chunks_ = nullptr;
    u8* at_ = nullptr;
    u8* end_ = nullptr;
    size_t used_ = 0;
};

inline u64 mix(u64 a, u64 b) {
    a = (a ^ b) * 0x9E3779B97F4A7C15ull;
    return a ^ a >> 29;
}
inline u64 mix(const void* a, u64 b) { return mix(u64(uintptr_t(a)), b); }

u64 hashBytes(const void* data, size_t size, u64 seed = 0xCBF29CE484222325ull);

std::string format(const char* pattern, ...) __attribute__((format(printf, 1, 2)));
// What went wrong and cannot be told to a program: written to the log.
void note(const char* pattern, ...) __attribute__((format(printf, 1, 2)));
[[noreturn]] void fatal(const char* pattern, ...) __attribute__((format(printf, 1, 2)));
extern void (*beforeEnd)();                 // tells more when fatal is about to end it all
extern void (*onFatal)(const char* why);    // and this one remembers that it did
extern void (*noteSink)(const char* text);

std::string toUtf8(const char16* text, size_t length);
std::u16string toUtf16(std::string_view text);
inline bool same(const char* a, const char* b) { return a == b || !strcmp(a, b); }
inline bool mentions(const char* text, const char* what) {   // whatever the size of the letters
    for (const size_t length = strlen(what); *text; text++) if (!strncasecmp(text, what, length)) return true;
    return false;
}
inline bool startsWith(const char* text, const char* with) { return !strncmp(text, with, strlen(with)); }
inline bool endsWith(std::string_view text, std::string_view with) { return text.size() >= with.size() && text.substr(text.size() - with.size()) == with; }

using Guard = std::lock_guard<std::recursive_mutex>;

} // namespace clr
