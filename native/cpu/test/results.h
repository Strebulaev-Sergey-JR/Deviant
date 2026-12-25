// What both sides of the test share.
#pragma once
#include <sys/mman.h>

#include <cstdint>
#include <cstdio>

#include "cases.h"

namespace test {

constexpr uint64_t SEED = 20261225;
constexpr uint64_t CODE_SIZE = 8u << 20, PROGRAM_STACK = CODE + CODE_SIZE - 0x1000;
constexpr uint32_t PROGRAMS = 11, WHOLE_PROGRAMS = 7;  // the others work with fractions

struct Result {
    uint64_t gpr[16];
    uint64_t flags;
    uint64_t memory;
};
struct VectorResult {
    uint8_t vector[16][16];
    uint64_t media[8];
    uint8_t upper[16][16];
};

inline bool mapAt(uint64_t at, uint64_t size) {
    void* const wanted = reinterpret_cast<void*>(uintptr_t(at));
    return mmap(wanted, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == wanted;
}

inline bool mapMemory() { return mapAt(CODE, CODE_SIZE) && mapAt(DATA, DATA_SIZE); }

// The memory behind the program stays empty, as it expects.
inline bool loadProgram(const char* path) {
    if (!mapAt(CODE, CODE_SIZE)) return false;
    FILE* in = fopen(path, "rb");
    if (!in) return false;
    const size_t size = fread(reinterpret_cast<void*>(uintptr_t(CODE)), 1, CODE_SIZE, in);
    fclose(in);
    return size > 0;
}

}  // namespace test
