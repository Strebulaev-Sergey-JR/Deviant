#include "system.h"

namespace cpu::system {

namespace {

constexpr int ROUNDS = 5;

// Loads and stores that can take a distance get one here, though the address is the same.
constexpr int DISTANCE = 64;

// Not one of the ways that are used: a plain load whose address depends on what the one before gave. That
// keeps loads in order too, and unlike `ldar` it does not wait for a store that keeps the order. It is
// measured to learn what that would bring.
constexpr auto LINKED = static_cast<Loads>(3);

template <Loads WAY, bool DISTANT> inline uint64_t load(const uint64_t* from, [[maybe_unused]] uint64_t& link) {
    if constexpr (WAY == LINKED) {
        uint64_t linked;
        asm volatile("ldr %0, [%2, %1]\n\teor %1, %0, %0" : "=&r"(linked), "+r"(link) : "r"(from) : "memory");
        return linked;
    }
    register uint64_t value asm("x9");
    register const uint64_t* at asm("x10") = DISTANT ? from - DISTANCE / 8 : from;
    if constexpr (DISTANT) asm volatile(".inst 0xD9440149" : "=r"(value) : "r"(at) : "memory");  // ldapur
    else if constexpr (WAY == Loads::Newer) asm volatile(".inst 0xF8BFC149" : "=r"(value) : "r"(at) : "memory");  // ldapr, spelled so that no compiler minds
    else if constexpr (WAY == Loads::Acquire) asm volatile("ldar %0, [%1]" : "=r"(value) : "r"(at) : "memory");
    else asm volatile("ldr %0, [%1]\n\tdmb ishld" : "=r"(value) : "r"(at) : "memory");
    return value;
}

template <Stores WAY, bool DISTANT> inline void store(uint64_t* to, uint64_t value) {
    if constexpr (DISTANT) {
        register uint64_t what asm("x9") = value;
        register uint64_t* at asm("x10") = to - DISTANCE / 8;
        asm volatile(".inst 0xD9040149" : : "r"(at), "r"(what) : "memory");  // stlur
    } else if constexpr (WAY == Stores::Release) asm volatile("stlr %1, [%0]" : : "r"(to), "r"(value) : "memory");
    else if constexpr (WAY == Stores::Fenced) asm volatile("dmb ishst\n\tstr %1, [%0]" : : "r"(to), "r"(value) : "memory");
    else asm volatile("dmb ish\n\tstr %1, [%0]" : : "r"(to), "r"(value) : "memory");
}

inline uint64_t plain(const uint64_t* from) {
    uint64_t value;
    asm volatile("ldr %0, [%1]" : "=r"(value) : "r"(from) : "memory");
    return value;
}

// What only looks things up: each load says where the next one goes.
template <Loads LOADS, bool DISTANT> uint64_t tryReading(uint64_t* memory) {
    uint64_t best = ~0ull;
    for (int n = 0; n < 0x208; n++) memory[n] = 0;
    for (int round = 0; round < ROUNDS; round++) {
        const uint64_t start = ticks();
        uint64_t* at = memory;
        uint64_t link = 0;
        for (uint64_t n = 0; n < 500; n++) {
            const uint64_t a = load<LOADS, DISTANT>(at, link), b = load<LOADS, DISTANT>(at + 3, link), c = plain(at + 5), d = load<LOADS, DISTANT>(at + 6, link);
            at = memory + ((n * 24 + a + b + c + d) & 0x1F8);
        }
        const uint64_t took = ticks() - start;
        if (took < best) best = took;
    }
    return best;
}

// About what programs do: more loads than stores, one of them of what was only just stored, and some
// of the stack in between, which need no order but have to wait for fences like all others.
template <Loads LOADS, Stores STORES, bool DISTANT> uint64_t tryBoth(uint64_t* memory) {
    uint64_t best = ~0ull;
    for (int round = 0; round < ROUNDS; round++) {
        const uint64_t start = ticks();
        uint64_t* at = memory;
        uint64_t link = 0;
        for (uint64_t n = 0; n < 500; n++) {
            const uint64_t a = load<LOADS, DISTANT>(at + 8, link), b = plain(at + 32);
            store<STORES, DISTANT>(at, n + (a & 1));
            const uint64_t c = load<LOADS, DISTANT>(at + 16, link), d = load<LOADS, DISTANT>(at, link);
            store<STORES, DISTANT>(at + 24, d);
            const uint64_t e = plain(at + 40), f = load<LOADS, DISTANT>(at + 9, link);
            // Where the next ones go depends on these, as it often does.
            at = memory + ((n * 8 + ((b ^ c ^ e ^ f) & 8)) & 0x1F8);
        }
        const uint64_t took = ticks() - start;
        if (took < best) best = took;
    }
    return best;
}

// And what others do, that write one thing after the other. What costs little between loads may cost much here.
template <Loads LOADS, Stores STORES, bool DISTANT> uint64_t tryWriting(uint64_t* memory) {
    uint64_t best = ~0ull;
    for (int round = 0; round < ROUNDS; round++) {
        const uint64_t start = ticks();
        uint64_t* at = memory;
        uint64_t link = 0;
        for (uint64_t n = 0; n < 500; n++) {
            const uint64_t a = load<LOADS, DISTANT>(at + 8, link), b = plain(at + 32);
            store<STORES, DISTANT>(at, n + (a & 1));
            store<STORES, DISTANT>(at + 1, n);
            store<STORES, DISTANT>(at + 24, b);
            const uint64_t c = load<LOADS, DISTANT>(at + 16, link);
            store<STORES, DISTANT>(at + 2, c);
            at = memory + ((n * 8 + ((b ^ c) & 8)) & 0x1F8);
        }
        const uint64_t took = ticks() - start;
        if (took < best) best = took;
    }
    return best;
}

// And what fills large tables: there is no load in between that would have to wait anyway, and hardly
// anything it writes to is in the nearest cache. Where each store waits for the one before it, all this adds up.
constexpr size_t FAR = 32768;  // numbers, which are 256 KB
template <Stores STORES, bool DISTANT> uint64_t tryFar(uint64_t* memory) {
    uint64_t best = ~0ull;
    for (int round = 0; round < ROUNDS; round++) {
        const uint64_t start = ticks();
        for (uint64_t n = 0; n < 2000; n++) store<STORES, DISTANT>(memory + n * 61 % (FAR - DISTANCE / 8), n);
        const uint64_t took = ticks() - start;
        if (took < best) best = took;
    }
    return best;
}

// How long each kind of work took.
constexpr int KINDS = OrderCosts::KINDS;
struct Cost { uint64_t of[KINDS]; };
template <Loads LOADS, Stores STORES, bool DISTANT = false> Cost tryOut(uint64_t* memory) {
    // Never the start of it, for some come from before the address.
    memory += DISTANCE / 8;
    return {{tryReading<LOADS, DISTANT>(memory), tryBoth<LOADS, STORES, DISTANT>(memory), tryWriting<LOADS, STORES, DISTANT>(memory), tryFar<STORES, DISTANT>(memory)}};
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

OrderCosts fastestOrder(Options& options, bool newer) {
    auto* const memory = static_cast<uint64_t*>(takeRoom(FAR * sizeof(uint64_t)));
    const FastestCore there;
    options.loads = newer ? Loads::Newer : Loads::Acquire;
    options.stores = Stores::Release;
    const Loads usualLoads = options.loads;
    const Cost usual = newer ? tryOut<Loads::Newer, Stores::Release>(memory) : tryOut<Loads::Acquire, Stores::Release>(memory);
    // Nobody knows what a program does most. So another way has to be clearly faster at some kind of work
    // and may not be slower at any. Where that is not certain, all stays as it is.
    double least = KINDS;
    OrderCosts costs;
    int way = 0;
    const auto note = [&](const Cost& took) {
        for (int n = 0; n < KINDS; n++) {
            const uint64_t part = took.of[n] * 100 / (usual.of[n] + 1);
            costs.of[way][n] = uint16_t(part < 9999 ? part : 9999);
        }
        way++;
    };
    const auto consider = [&](Loads loads, Stores stores, Cost took) {
        note(took);
        // What is the same in both takes equally long, whatever was measured.
        if (loads == usualLoads) took.of[0] = usual.of[0];
        if (stores == Stores::Release) took.of[KINDS - 1] = usual.of[KINDS - 1];
        double all = 0;
        bool isFaster = false;
        for (int n = 0; n < KINDS; n++) {
            if (took.of[n] > usual.of[n]) return;
            isFaster |= took.of[n] < usual.of[n] - usual.of[n] / 8;
            all += double(took.of[n]) / double(usual.of[n] + 1);
        }
        if (!isFaster || all >= least) return;
        least = all;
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
    note(tryOut<LINKED, Stores::Release>(memory));
    // A distance saves an instruction each time, but on some processors such loads wait for the stores before them.
    if (options.extras.offsets && newer) {
        const Cost distant = tryOut<Loads::Newer, Stores::Release, true>(memory);
        for (int n = 0; n < KINDS; n++) if (distant.of[n] > usual.of[n] + usual.of[n] / 16) options.extras.offsets = false;
    }
    giveRoom(memory, FAR * sizeof(uint64_t));
    return costs;
}

}  // namespace cpu::system
