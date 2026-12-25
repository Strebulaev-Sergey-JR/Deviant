#include "system.h"

namespace cpu::system {

namespace {

template <Loads WAY> inline uint64_t load(const uint64_t* from) {
    register uint64_t value asm("x9");
    register const uint64_t* at asm("x10") = from;
    if constexpr (WAY == Loads::Newer) asm volatile(".inst 0xF8BFC149" : "=r"(value) : "r"(at) : "memory");  // ldapr, spelled so that no compiler minds
    else if constexpr (WAY == Loads::Acquire) asm volatile("ldar %0, [%1]" : "=r"(value) : "r"(at) : "memory");
    else asm volatile("ldr %0, [%1]\n\tdmb ishld" : "=r"(value) : "r"(at) : "memory");
    return value;
}

template <Stores WAY> inline void store(uint64_t* to, uint64_t value) {
    if constexpr (WAY == Stores::Release) asm volatile("stlr %1, [%0]" : : "r"(to), "r"(value) : "memory");
    else if constexpr (WAY == Stores::Fenced) asm volatile("dmb ishst\n\tstr %1, [%0]" : : "r"(to), "r"(value) : "memory");
    else asm volatile("dmb ish\n\tstr %1, [%0]" : : "r"(to), "r"(value) : "memory");
}

inline uint64_t plain(const uint64_t* from) {
    uint64_t value;
    asm volatile("ldr %0, [%1]" : "=r"(value) : "r"(from) : "memory");
    return value;
}

// About what programs do: more loads than stores, one of them of what was only just stored, and some
// of the stack in between, which need no order but have to wait for fences like all others.
template <Loads LOADS, Stores STORES> uint64_t tryOut(uint64_t* memory) {
    uint64_t best = ~0ull;
    for (int round = 0; round < 8; round++) {
        const uint64_t start = ticks();
        uint64_t* at = memory;
        for (uint64_t n = 0; n < 500; n++) {
            const uint64_t a = load<LOADS>(at + 8), b = plain(at + 32);
            store<STORES>(at, n + (a & 1));
            const uint64_t c = load<LOADS>(at + 16), d = load<LOADS>(at);
            store<STORES>(at + 24, d);
            const uint64_t e = plain(at + 40), f = load<LOADS>(at + 9);
            // Where the next ones go depends on these, as it often does.
            at = memory + ((n * 8 + ((b ^ c ^ e ^ f) & 8)) & 0x1F8);
        }
        const uint64_t took = ticks() - start;
        if (took < best) best = took;
    }
    return best;
}

}  // namespace

Extras extras() {
    // The system answers this in place of the processor, and only tells what all cores have.
    uint64_t first, second;
    asm volatile("mrs %0, S3_0_C0_C6_0" : "=r"(first));
    asm volatile("mrs %0, S3_0_C0_C6_1" : "=r"(second));
    const auto field = [](uint64_t from, int at) { return from >> at & 15; };
    Extras result;
    result.newer = field(second, 20) >= 1;
    result.offsets = field(second, 20) >= 2;
    result.atomics = field(first, 20) >= 2;
    result.checkSum = field(first, 16) >= 1;
    result.aes = field(first, 4) >= 1;
    result.multiply = field(first, 4) >= 2;
    return result;
}

void fastestOrder(Options& options, bool newer) {
    alignas(64) static uint64_t memory[1024];
    const FastestCore there;
    options.loads = newer ? Loads::Newer : Loads::Acquire;
    options.stores = Stores::Release;
    // The others are longer, so they have to be better by more than a little.
    uint64_t least = newer ? tryOut<Loads::Newer, Stores::Release>(memory) : tryOut<Loads::Acquire, Stores::Release>(memory);
    least -= least / 8;
    const auto consider = [&](Loads loads, Stores stores, uint64_t took) {
        if (took >= least) return;
        least = took;
        options.loads = loads;
        options.stores = stores;
    };
    consider(Loads::Fenced, Stores::Release, tryOut<Loads::Fenced, Stores::Release>(memory));
    consider(Loads::Fenced, Stores::Fenced, tryOut<Loads::Fenced, Stores::Fenced>(memory));
    consider(Loads::Fenced, Stores::Barred, tryOut<Loads::Fenced, Stores::Barred>(memory));
    if (newer) consider(Loads::Newer, Stores::Fenced, tryOut<Loads::Newer, Stores::Fenced>(memory));
    else consider(Loads::Acquire, Stores::Fenced, tryOut<Loads::Acquire, Stores::Fenced>(memory));
    if (newer) consider(Loads::Newer, Stores::Barred, tryOut<Loads::Newer, Stores::Barred>(memory));
    else consider(Loads::Acquire, Stores::Barred, tryOut<Loads::Acquire, Stores::Barred>(memory));
}

}  // namespace cpu::system
