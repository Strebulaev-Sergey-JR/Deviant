#include "system.h"

namespace cpu::system {

namespace {

enum Way { Ordered, Newer, Fenced };

// About what programs do: three loads to a store, all at different places.
template <Way WAY> uint64_t tryOut(uint64_t* memory) {
    uint64_t best = ~0ull;
    for (int round = 0; round < 6; round++) {
        const uint64_t start = ticks();
        uint64_t* at = memory;
        for (int n = 0; n < 1000; n++) {
            uint64_t a, b, c;
            uint64_t *const p = at + 8, *const q = at + 16, *const r = at + 24;
            if constexpr (WAY == Fenced) {
                asm volatile("stlr %3, [%4]\n\tldr %0, [%5]\n\tdmb ishld\n\tldr %1, [%6]\n\tdmb ishld\n\tldr %2, [%7]\n\tdmb ishld"
                    : "=&r"(a), "=&r"(b), "=&r"(c) : "r"(uint64_t(n)), "r"(at), "r"(p), "r"(q), "r"(r) : "memory");
            } else if constexpr (WAY == Newer) {
                // ldapr, spelled so that no compiler minds.
                register uint64_t x0 asm("x9");
                register uint64_t* x1 asm("x10") = p;
                asm volatile("stlr %1, [%2]\n\t.inst 0xF8BFC149" : "=&r"(x0) : "r"(uint64_t(n)), "r"(at), "r"(x1) : "memory");
                a = x0;
                x1 = q;
                asm volatile(".inst 0xF8BFC149" : "=&r"(x0) : "r"(x1) : "memory");
                b = x0;
                x1 = r;
                asm volatile(".inst 0xF8BFC149" : "=&r"(x0) : "r"(x1) : "memory");
                c = x0;
            } else {
                asm volatile("stlr %3, [%4]\n\tldar %0, [%5]\n\tldar %1, [%6]\n\tldar %2, [%7]"
                    : "=&r"(a), "=&r"(b), "=&r"(c) : "r"(uint64_t(n)), "r"(at), "r"(p), "r"(q), "r"(r) : "memory");
            }
            // Where the next ones go depends on these, as it often does.
            at = memory + ((uint64_t(n) * 8 + ((a ^ b ^ c) & 8)) & 0x1F8);
        }
        const uint64_t took = ticks() - start;
        if (took < best) best = took;
    }
    return best;
}

}  // namespace

bool fencesAreFaster(bool newer) {
    alignas(64) static uint64_t memory[1024];
    // Fences hold up more than was tried here, so they have to be better by far.
    return tryOut<Fenced>(memory) * 2 < (newer ? tryOut<Newer>(memory) : tryOut<Ordered>(memory));
}

}  // namespace cpu::system
