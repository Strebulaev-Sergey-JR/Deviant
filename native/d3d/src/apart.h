// A 32-bit game on a phone is drawn for by an engine outside of it, see native/d3d/split. What that one
// has to do differently goes through here.
#pragma once
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <malloc.h>

namespace gd {

#ifdef GD_APART
constexpr bool FOR_32_BITS = true;

HANDLE startThread(DWORD(WINAPI* run)(void*), void* with, size_t stack);

// Memory whose address the game may be given.
void* sharedMemory(size_t size);
void freeShared(void* memory);

// As the game sees it, which may have set it itself. Only for a thread of the game's.
DWORD variable(const char* name, char* out, DWORD size);
#else
constexpr bool FOR_32_BITS = sizeof(void*) == 4;

inline HANDLE startThread(DWORD(WINAPI* run)(void*), void* with, size_t stack) {
    return CreateThread(nullptr, stack, run, with, stack ? STACK_SIZE_PARAM_IS_A_RESERVATION : 0, nullptr);
}

// Lies so that the widest instructions can write it.
inline void* sharedMemory(size_t size) { return _aligned_malloc(size, 64); }
inline void freeShared(void* memory) { _aligned_free(memory); }

inline DWORD variable(const char* name, char* out, DWORD size) { return GetEnvironmentVariableA(name, out, size); }
#endif

// For the containers of the standard library that hold such memory.
template <class T>
struct GameMemory {
    using value_type = T;
    GameMemory() = default;
    template <class U>
    GameMemory(const GameMemory<U>&) {}
    T* allocate(size_t count) {
        void* memory = sharedMemory(count * sizeof(T));
        if (!memory) abort();
        return static_cast<T*>(memory);
    }
    void deallocate(T* memory, size_t) { freeShared(memory); }
    template <class U>
    bool operator==(const GameMemory<U>&) const { return true; }
};

}  // namespace gd
