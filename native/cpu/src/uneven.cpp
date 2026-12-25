// Changes of memory in one go at addresses that are no multiple of the size. x86 allows them
// anywhere, ARM does not: there such an instruction stops the program. Some programs rely on them
// all the same. Steam, for one, has locks of Windows at odd addresses.
#include "uneven.h"

#include <cstring>

#include "cpu.h"

namespace cpu {

uint32_t unevenLock = 0;

namespace {

constexpr uint32_t STORES = 0x0800FC00, STORES_LOOSELY = 0x08007C00, LOADS = 0x085FFC00, LOADS_LOOSELY = 0x085F7C00;

uint64_t load(uint64_t at, uint32_t size) {
    uint64_t value = 0;
    memcpy(&value, reinterpret_cast<const void*>(at), size);
    asm volatile("dmb ish" : : : "memory");
    return value;
}

// Writes what is there already, so that memory that cannot be written says so before a lock is held.
void probe(uint64_t at) {
    uint32_t value, failed;
    do {
        asm volatile("ldaxrb %w0, [%2]\n\tstlxrb %w1, %w0, [%2]" : "=&r"(value), "=&r"(failed) : "r"(at) : "memory");
    } while (failed);
}

}  // namespace

bool swapUneven(uint64_t at, uint32_t size, uint64_t old, uint64_t next) {
    const uint64_t start = at & ~15ull, offset = at & 15;
    if (offset + size <= 16) {
        // The processor can change the 16 bytes around it at once.
        uint64_t was[2], will[2], now[2];
        memcpy(was, reinterpret_cast<const void*>(start), 16);
        if (memcmp(reinterpret_cast<uint8_t*>(was) + offset, &old, size)) return false;
        memcpy(will, was, 16);
        memcpy(reinterpret_cast<uint8_t*>(will) + offset, &next, size);
        uint32_t failed;
        do {
            asm volatile("ldaxp %0, %1, [%2]" : "=&r"(now[0]), "=&r"(now[1]) : "r"(start) : "memory");
            if (now[0] != was[0] || now[1] != was[1]) {
                asm volatile("clrex");
                return false;
            }
            asm volatile("stlxp %w0, %1, %2, [%3]" : "=&r"(failed) : "r"(will[0]), "r"(will[1]), "r"(start) : "memory");
        } while (failed);
        return true;
    }
    // Nothing reaches across, so all who do this wait for one another.
    probe(at);
    probe(at + size - 1);
    while (__atomic_exchange_n(&unevenLock, 1, __ATOMIC_ACQUIRE)) asm volatile("yield");
    const bool same = load(at, size) == old;
    if (same) memcpy(reinterpret_cast<void*>(at), &next, size);
    __atomic_store_n(&unevenLock, 0, __ATOMIC_RELEASE);
    return same;
}

int doUneven(State& state, uint32_t instruction, uint64_t (&x)[32]) {
    const uint32_t size = 1u << (instruction >> 30), kind = instruction & 0x3FFFFC00;
    const uint64_t at = x[instruction >> 5 & 31], mask = size == 8 ? ~0ull : (1ull << 8 * size) - 1;
    const int value = int(instruction & 31);
    if (size == 1) return NOT_DONE;
    if (kind == LOADS || kind == LOADS_LOOSELY || kind == 0x08DFFC00 || kind == 0x38BFC000) {
        const uint64_t found = load(at, size);
        if (kind == LOADS || kind == LOADS_LOOSELY) {
            // The store that belongs to it finds out whether anything changed in between.
            state.exclusive = at;
            state.exclusiveValue = found;
            state.exclusiveSize = size;
        }
        if (value == 31) return NOTHING_CHANGED;
        x[value] = found;
        return value;
    }
    const uint64_t next = value == 31 ? 0 : x[value] & mask;
    if (kind == 0x089FFC00) {
        while (!swapUneven(at, size, load(at, size), next)) {}
        return NOTHING_CHANGED;
    }
    const uint32_t store = instruction & 0x3FE0FC00;
    if (store == STORES || store == STORES_LOOSELY) {
        const int failed = int(instruction >> 16 & 31);
        const bool done = state.exclusiveSize == size && state.exclusive == at && swapUneven(at, size, state.exclusiveValue, next);
        state.exclusiveSize = 0;
        if (failed == 31) return NOTHING_CHANGED;
        x[failed] = !done;
        return failed;
    }
    return NOT_DONE;
}

}  // namespace cpu
