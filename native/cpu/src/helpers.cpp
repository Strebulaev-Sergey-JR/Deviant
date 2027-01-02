// The parts of x86 too rare to be written out in place.
#include <cstring>

#include "extended.h"
#include "system.h"
#include "translator.h"

namespace cpu {

void helpFlagsToStack(State* state, uint32_t size) {
    const uint64_t flags = state->flags();
    state->gpr[4] -= size;
    memcpy(reinterpret_cast<void*>(state->gpr[4]), &flags, size);
}

void helpFlagsFromStack(State* state, uint32_t size) {
    uint64_t flags = 0;
    memcpy(&flags, reinterpret_cast<const void*>(state->gpr[4]), size);
    state->gpr[4] += size;
    state->setFlags(uint32_t(flags));
}

void helpLoadAh(State* state, uint32_t) {
    state->gpr[0] = (state->gpr[0] & ~0xFF00ull) | uint64_t(uint8_t(state->flags())) << 8;
}

void helpStoreAh(State* state, uint32_t) {
    state->setFlags((state->flags() & ~0xFFu) | (state->gpr[0] >> 8 & 0xFF));
}

void helpRotateThroughCarry(State* state, uint32_t sizeAndDirection) {
    const int size = sizeAndDirection & 0xFF, bits = 8 * size;
    const bool right = sizeAndDirection >> 8;
    const uint64_t mask = size == 8 ? ~0ull : (1ull << bits) - 1;
    uint64_t value = state->argument[0] & mask;
    const int count = int(state->argument[1] & (size == 8 ? 63 : 31)) % (bits + 1);
    uint32_t flags = state->flags();
    bool carry = flags & 1;
    for (int n = 0; n < count; n++) {
        if (right) {
            const bool out = value & 1;
            value = value >> 1 | uint64_t(carry) << (bits - 1);
            carry = out;
        } else {
            const bool out = value >> (bits - 1) & 1;
            value = (value << 1 | uint64_t(carry)) & mask;
            carry = out;
        }
    }
    if (count) {
        const bool top = value >> (bits - 1) & 1, below = value >> (bits - 2) & 1;
        const bool overflow = right ? top != below : top != carry;
        flags = (flags & ~0x801u) | uint32_t(carry) | uint32_t(overflow) << 11;
        state->setFlags(flags);
    }
    state->result = value;
}

void helpDivide(State* state, uint32_t isSigned) {
    const unsigned __int128 whole = (unsigned __int128)state->gpr[2] << 64 | state->gpr[0];
    const uint64_t by = state->argument[0];
    state->fault = 1;
    if (!by) return;
    if (isSigned) {
        const bool negative = state->gpr[2] >> 63, negativeBy = by >> 63;
        const unsigned __int128 size = negative ? -whole : whole;
        const uint64_t sizeBy = negativeBy ? 0 - by : by;
        const unsigned __int128 quotient = size / sizeBy;
        const uint64_t rest = uint64_t(size % sizeBy);
        const uint64_t largest = (1ull << 63) - (negative == negativeBy);
        if (quotient > largest) return;
        state->gpr[0] = negative != negativeBy ? 0 - uint64_t(quotient) : uint64_t(quotient);
        state->gpr[2] = negative ? 0 - rest : rest;
    } else {
        if (state->gpr[2] >= by) return;
        state->gpr[0] = uint64_t(whole / by);
        state->gpr[2] = uint64_t(whole % by);
    }
    state->fault = 0;
}

Facts facts;

void helpCpuId(State* state, uint32_t wideAndAvx) {
    const bool wide = wideAndAvx & 1, avx = wideAndAvx & 2;
    const uint32_t leaf = uint32_t(state->gpr[0]), part = uint32_t(state->gpr[1]);
    const uint32_t cores = facts.processors < 1 ? 1 : facts.processors > 64 ? 64 : facts.processors;
    uint32_t bits = 0;  // as many as it takes to number the cores
    while (1u << bits < cores) bits++;
    uint32_t a = 0, b = 0, c = 0, d = 0;
    // Tells only of what is really here: SSE up to 4.2, MMX, the x87 unit, the time stamp, both
    // paired exchanges, conditional moves, counting of bits and swapping moves.
    // With AVX it is what came with it as well: AVX2, FMA, F16C, both sets for single bits.
    switch (leaf) {
        case 0: a = avx ? 13 : 11; b = 0x756E6547; d = 0x49656E69; c = 0x6C65746E; break;
        case 1:
            a = 0x000006F0;
            b = 8 << 8 | cores << 16;  // the size of a line of the cache, and the cores
            c = (wide ? 1u << 13 : 0) | 0x00D80201 | (avx ? 0x3C001000 : 0) | (facts.extras.aes ? 1u << 25 : 0) | (facts.extras.multiply ? 1u << 1 : 0);
            d = 0x07888111 | (cores > 1 ? 1u << 28 : 0);
            break;
        case 2: a = 0x00FEFF01; break;  // the caches are described by the leaf 4
        case 4: {
            // Its level, kind, size and ways, and how many share it: those most phones have.
            struct Cache { uint32_t level, kind, kilobytes, ways, shared; };
            static const Cache CACHES[] = {{1, 1, 32, 8, 0}, {1, 2, 32, 8, 0}, {2, 3, 1024, 16, 1}};
            if (part >= 3) break;
            const Cache& cache = CACHES[part];
            const uint32_t all = (1u << bits) - 1;
            a = cache.kind | cache.level << 5 | 1u << 8 | (cache.shared ? all : 0) << 14 | (all < 63 ? all : 63) << 26;
            b = 63 | (cache.ways - 1) << 22;
            c = cache.kilobytes * 1024 / 64 / cache.ways - 1;
            break;
        }
        // Copies in one instruction are fast here, and libraries of C then use them for all that is long.
        case 7: if (!part) b = 1u << 9 | (avx ? 1u << 3 | 1u << 5 | 1u << 8 : 0); break;
        case 11:
            c = part & 0xFF;
            if (part == 0) b = 1, c |= 1 << 8;
            if (part == 1) a = bits, b = cores, c |= 2 << 8;
            break;
        case 13:
            if (!avx) break;
            if (part == 0) { a = 7; b = c = 832; }
            if (part == 2) { a = 256; b = 576; }
            break;
        case 0x80000000: a = 0x80000008; break;
        case 0x80000001: c = 1u << 5 | (wide ? 1 : 0) | 1u << 8; d = 1u << 27 | (wide ? 1u << 29 | 1u << 20 : 0); break;
        case 0x80000002: case 0x80000003: case 0x80000004: {
            static const char NAME[48] = "Deviant Processor @ 2.00GHz";
            uint32_t words[4];
            memcpy(words, NAME + 16 * (leaf - 0x80000002), sizeof(words));
            a = words[0], b = words[1], c = words[2], d = words[3];
            break;
        }
        case 0x80000006: c = 1024u << 16 | 8 << 12 | 64; break;
        case 0x80000007: d = 1u << 8; break;  // the time stamp counts evenly
        case 0x80000008: a = 48 << 8 | 36; break;
        case 0x40000000: a = 0x40000001; b = 0x69766544; c = 0x20746E61; d = 0x20555043; break;  // "Deviant CPU "
        case 0x40000001:
            a = uint32_t(facts.strict) | uint32_t(facts.loads) << 4 | uint32_t(facts.stores) << 8;
            b = __atomic_load_n(&facts.lists, __ATOMIC_RELAXED);
            c = __atomic_load_n(&facts.wholes, __ATOMIC_RELAXED);
            d = __atomic_load_n(&facts.ahead, __ATOMIC_RELAXED);
            break;
    }
    state->gpr[0] = a;
    state->gpr[3] = b;
    state->gpr[1] = c;
    state->gpr[2] = d;
}

// Arithmetic on decimal digits, which only 32-bit programs can ask for.
void helpDecimal(State* state, uint32_t codeAndBase) {
    const uint32_t code = codeAndBase >> 8, base = codeAndBase & 0xFF;
    uint32_t flags = state->flags();
    uint8_t low = uint8_t(state->gpr[0]), high = uint8_t(state->gpr[0] >> 8);
    const bool half = flags & 16, carry = flags & 1;
    switch (code) {
        case 0x27: case 0x2F: {
            const uint8_t old = low;
            bool nowHalf = false, nowCarry = false;
            const int by = code == 0x27 ? 1 : -1;
            if ((old & 15) > 9 || half) {
                nowCarry = carry || (by > 0 ? old > 0xF9 : old < 6);
                low = uint8_t(low + 6 * by);
                nowHalf = true;
            }
            if (old > 0x99 || carry) {
                low = uint8_t(low + 0x60 * by);
                nowCarry = true;
            } else if (by > 0) {
                nowCarry = false;
            }
            flags = (flags & ~0x11u) | uint32_t(nowHalf) << 4 | uint32_t(nowCarry);
            break;
        }
        case 0x37: case 0x3F: {
            const bool adjusts = (low & 15) > 9 || half;
            if (adjusts) {
                const uint16_t both = uint16_t((high << 8 | low) + (code == 0x37 ? 0x106 : -0x106));
                low = uint8_t(both);
                high = uint8_t(both >> 8);
            }
            low &= 15;
            flags = (flags & ~0x11u) | (adjusts ? 0x11 : 0);
            state->gpr[0] = (state->gpr[0] & ~0xFFFFull) | uint64_t(high) << 8 | low;
            state->setFlags(flags);
            return;
        }
        case 0xD4:
            state->fault = !base;
            if (!base) return;
            high = uint8_t(low / base);
            low = uint8_t(low % base);
            break;
        default:
            low = uint8_t(low + high * base);
            high = 0;
            break;
    }
    state->gpr[0] = (state->gpr[0] & ~0xFFFFull) | uint64_t(high) << 8 | low;
    flags = (flags & ~0xC4u) | (low ? 0 : 64) | (low & 0x80) | (__builtin_parity(low) ? 0 : 4);
    state->setFlags(flags);
}

void helpTimeStamp(State* state, uint32_t withProcessor) {
    if (withProcessor) state->gpr[1] = 0;
    const uint64_t now = system::ticks();
    state->gpr[0] = uint32_t(now);
    state->gpr[2] = now >> 32;
}

void helpCheckSum(State* state, uint32_t size) {
    uint32_t sum = uint32_t(state->argument[1]);
    for (uint32_t n = 0; n < size; n++) {
        sum ^= uint8_t(state->argument[0] >> 8 * n);
        for (int bit = 0; bit < 8; bit++) sum = sum >> 1 ^ (sum & 1 ? 0x82F63B78 : 0);
    }
    state->result = sum;
}

// ---- Vectors ----

namespace {

typedef uint8_t Bytes __attribute__((vector_size(16)));
typedef int8_t SignedBytes __attribute__((vector_size(16)));
typedef uint16_t Halves __attribute__((vector_size(16)));
typedef int16_t SignedHalves __attribute__((vector_size(16)));

// A bit for each of the numbers, which are all ones or all zeros.
uint32_t bitsOf(const void* numbers, bool halves) {
    uint64_t parts[2];
    memcpy(parts, numbers, 16);
    if (halves) {
        const auto four = [](uint64_t part) { return uint32_t((part & 0x0001000100010001) * 0x0001000200040008 >> 48 & 15); };
        return four(parts[0]) | four(parts[1]) << 4;
    }
    const auto eight = [](uint64_t part) { return uint32_t((part & 0x0101010101010101) * 0x0102040810204080 >> 56); };
    return eight(parts[0]) | eight(parts[1]) << 8;
}

// Every character of one text compared with every one of the other, or as `kind` asks for. Where the
// texts end tells `lengthOf`, which is given the ones that are zero.
template <typename V, typename F> uint32_t compareAll(int kind, const uint8_t* first, const uint8_t* second, const F& lengthOf, int& firstLength, int& secondLength) {
    constexpr int COUNT = 16 / int(sizeof(V{}[0]));
    const auto bits = [](const auto& numbers) { return bitsOf(&numbers, COUNT == 8); };
    const auto everywhere = [](auto number) {
        V all;
        for (int n = 0; n < COUNT; n++) all[n] = number;
        return all;
    };
    V a, b;
    memcpy(&a, first, 16);
    memcpy(&b, second, 16);
    const V nothing{};
    firstLength = lengthOf(0, bits(a == nothing));
    secondLength = lengthOf(2, bits(b == nothing));
    const uint32_t valid = (1u << secondLength) - 1, whole = (1u << COUNT) - 1;
    uint32_t found = 0;
    switch (kind) {
        case 0:
            for (int k = 0; k < firstLength; k++) found |= bits(b == everywhere(a[k]));
            return found & valid;
        case 1:
            for (int k = 0; k + 1 < firstLength; k += 2) found |= bits(b >= everywhere(a[k])) & bits(b <= everywhere(a[k + 1]));
            return found & valid;
        case 2: {
            const int less = firstLength < secondLength ? firstLength : secondLength, more = firstLength + secondLength - less;
            return (bits(a == b) & ((1u << less) - 1)) | (whole & ~((1u << more) - 1));
        }
        default:
            found = whole;
            for (int k = 0; k < firstLength; k++) found &= (bits(b == everywhere(a[k])) & valid) >> k | (whole & ~(whole >> k));
            return found;
    }
}

// The text instructions compare every character of one operand with every one of the other.
void compareText(State* state, uint32_t code, uint32_t how, const uint8_t* first, const uint8_t* second, bool wide) {
    const int count = how & 1 ? 8 : 16, kind = how >> 2 & 3;
    const bool given = !(code & 2), index = code & 1;
    const auto lengthOf = [&](int reg, uint32_t zeros) {
        if (!given) return zeros ? __builtin_ctz(zeros) : count;
        int64_t length = wide ? int64_t(state->gpr[reg]) : int32_t(state->gpr[reg]);
        if (length < 0) length = length < -count ? count : -length;
        return int(length > count ? count : length);
    };
    int a = 0, b = 0;
    uint32_t found = 0;
    switch (how & 3) {
        case 0: found = compareAll<Bytes>(kind, first, second, lengthOf, a, b); break;
        case 1: found = compareAll<Halves>(kind, first, second, lengthOf, a, b); break;
        case 2: found = compareAll<SignedBytes>(kind, first, second, lengthOf, a, b); break;
        case 3: found = compareAll<SignedHalves>(kind, first, second, lengthOf, a, b); break;
    }
    const uint32_t all = (1u << count) - 1;
    if (how >> 4 & 1) found ^= how >> 5 & 1 ? (1u << b) - 1 : all;
    if (index) {
        state->gpr[1] = uint64_t(!found ? count : how >> 6 & 1 ? 31 - __builtin_clz(found) : __builtin_ctz(found));
    } else {
        uint8_t* to = state->vector[0];
        memset(to, 0, 16);
        if (how >> 6 & 1) {
            for (int n = 0; n < 16; n++) to[n] = found >> (count == 16 ? n : n / 2) & 1 ? 0xFF : 0;
        } else {
            memcpy(to, &found, 4);
        }
    }
    state->setFlags((state->flags() & 0x400) | uint32_t(found != 0) | uint32_t(b < count) << 6 |
        uint32_t(a < count) << 7 | (found & 1) << 11);
}

int distance(int a, int b) { return a > b ? a - b : b - a; }

}  // namespace

void helpVector(State* state, uint32_t codeAndRegisters) {
    const uint32_t code = codeAndRegisters >> 16 & 0xFF, how = codeAndRegisters >> 8 & 0xFF;
    uint8_t* const to = state->vector[codeAndRegisters & 15];
    if (code == 0x41) {
        // The smallest of eight, and where it was.
        uint16_t from[8], result[8] = {};
        memcpy(from, state->operand, 16);
        result[0] = from[0];
        for (uint16_t n = 1; n < 8; n++) {
            if (from[n] >= result[0]) continue;
            result[0] = from[n];
            result[1] = n;
        }
        memcpy(to, result, 16);
    } else if (code == 0x42) {
        uint8_t a[16];
        uint16_t result[8] = {};
        memcpy(a, to, 16);
        for (uint32_t n = 0; n < 8; n++) {
            for (uint32_t k = 0; k < 4; k++) result[n] = uint16_t(result[n] + distance(a[(how >> 2 & 1) * 4 + n + k], state->operand[(how & 3) * 4 + k]));
        }
        memcpy(to, result, 16);
    } else {
        // 60 to 63: a mask or an index, with the lengths given or marked by zero.
        compareText(state, code & 3, how, to, state->operand, codeAndRegisters >> 4 & 1);
    }
}

// Which parts of the state there are: those of the x87 unit, of SSE and of AVX.
void helpControlRegister(State* state, uint32_t) {
    state->gpr[0] = state->gpr[1] & 0xFFFFFFFF ? 0 : 7;
    state->gpr[2] = 0;
}

// Gathers the bits that a mask names at the lower end, or spreads them from there.
void helpBits(State* state, uint32_t spreads) {
    const uint64_t from = state->argument[0];
    uint64_t result = 0;
    int n = 0;
    for (uint64_t mask = state->argument[1]; mask; mask &= mask - 1, n++) {
        const uint64_t bit = mask & (0 - mask);
        if (spreads) result |= from >> n & 1 ? bit : 0;
        else result |= from & bit ? 1ull << n : 0;
    }
    state->result = result;
}

namespace {

// A register of AVX as one piece.
struct Long {
    uint8_t at[32];
    Long(const State* state, uint32_t reg) {
        memcpy(at, state->vector[reg], 16);
        memcpy(at + 16, state->upper[reg], 16);
    }
    void put(State* state, uint32_t reg) const {
        memcpy(state->vector[reg], at, 16);
        memcpy(state->upper[reg], at + 16, 16);
    }
    uint64_t get(uint32_t n, uint32_t size) const {
        uint64_t value = 0;
        memcpy(&value, at + n * size, size);
        return value;
    }
};

}  // namespace

void helpWide(State* state, uint32_t what) {
    const uint32_t code = what & 0xFF, reg = what >> 8 & 15, first = what >> 12 & 15;
    Long own(state, reg), other(state, first);
    if (code == 0x42) {
        // Sums of distances, with places of its own for each half.
        const uint32_t how = what >> 16 & 0xFF;
        Long result = own;
        for (uint32_t part = 0; part < 2; part++) {
            const uint32_t places = how >> 3 * part;
            const uint8_t* const a = other.at + 16 * part + (places >> 2 & 1) * 4;
            const uint8_t* const b = (part ? state->spare : state->operand) + (places & 3) * 4;
            for (uint32_t n = 0; n < 8; n++) {
                uint16_t sum = 0;
                for (uint32_t k = 0; k < 4; k++) sum = uint16_t(sum + distance(a[n + k], b[k]));
                memcpy(result.at + 16 * part + 2 * n, &sum, 2);
            }
        }
        return result.put(state, reg);
    }
    const uint32_t scale = what >> 20 & 3, size = what >> 23 & 1 ? 8 : 4;
    const bool both = what >> 22 & 1, wide = what >> 24 & 1;
    uint32_t count = (both ? 32 : 16) / size;
    const uint64_t base = state->argument[0];
    const auto asks = [&](uint32_t n) { return other.at[n * size + size - 1] >> 7; };
    if (code < 0x90) {
        for (uint32_t n = 0; n < count; n++) {
            auto* const at = reinterpret_cast<uint8_t*>(uintptr_t(base + n * size));
            if (code == 0x8E) {
                if (asks(n)) memcpy(at, own.at + n * size, size);
            } else if (asks(n)) {
                memcpy(own.at + n * size, at, size);
            } else {
                memset(own.at + n * size, 0, size);
            }
        }
        if (code == 0x8E) return;
        if (!both) memset(own.at + 16, 0, 16);
        return own.put(state, reg);
    }
    // Numbers from all over the memory. The places are of 32 bits, or of 64.
    const Long places(state, what >> 16 & 15);
    const bool far = code & 1;
    const uint32_t most = (both ? 32 : 16) / 8;
    if (far && count > most) count = most;
    for (uint32_t n = 0; n < count; n++) {
        if (!asks(n)) continue;
        const int64_t place = far ? int64_t(places.get(n, 8)) : int32_t(places.get(n, 4));
        uint64_t at = base + (uint64_t(place) << scale);
        if (!wide) at = uint32_t(at);
        memcpy(own.at + n * size, reinterpret_cast<const void*>(uintptr_t(at)), size);
    }
    const uint32_t used = count * size;
    memset(own.at + used, 0, 32 - used);
    own.put(state, reg);
    memset(state->vector[first], 0, 16);
    memset(state->upper[first], 0, 16);
}

// ---- The x87 unit ----

namespace {

uint64_t bitsOf(double value) {
    uint64_t bits;
    memcpy(&bits, &value, 8);
    return bits;
}

double fromBits(uint64_t bits) {
    double value;
    memcpy(&value, &bits, 8);
    return value;
}

constexpr uint64_t SIGN = 1ull << 63, REST = (1ull << 52) - 1;
int exponentOf(double value) { return int(bitsOf(value) >> 52 & 0x7FF); }
bool isFinite(double value) { return exponentOf(value) != 0x7FF; }
bool isNumber(double value) { return value == value; }

// Times a power of two.
double scaled(double value, int by) {
    if (value == 0 || !isFinite(value)) return value;
    for (; by > 1000; by -= 1000) value *= fromBits(uint64_t(1023 + 1000) << 52);
    // Below the normal numbers it must be rounded only once, so all but the last step stay above.
    if (by < -960) {
        const int whole = exponentOf(value) ? exponentOf(value) - 1023 : -1074;
        if (whole + by < -1022 && whole > -960) {
            value *= fromBits(uint64_t(1023 - 960 - whole) << 52);
            by += whole + 960;
            if (by < -1000) return value * 0.0;
            return value * fromBits(uint64_t(1023 + by) << 52);
        }
        for (; by < -1000; by += 1000) value *= fromBits(uint64_t(1023 - 1000) << 52);
    }
    return value * fromBits(uint64_t(1023 + by) << 52);
}

double logarithm2(double value) {
    if (!(value > 0) || !isFinite(value)) return system::logarithm(value);
    int exponent = 0;
    if (!exponentOf(value)) {
        value *= fromBits(uint64_t(1023 + 60) << 52);
        exponent = -60;
    }
    exponent += exponentOf(value) - 1023;
    double part = fromBits((bitsOf(value) & REST) | 1023ull << 52);
    if (part > 1.4142135623730951) {
        part /= 2;
        exponent++;
    }
    return exponent + system::logarithm(part) * 1.44269504088896340736;
}

// The logarithm of one more than the value, exact for small ones too.
double logarithmOfNext(double value) {
    const double next = 1 + value;
    if (next == 1) return value;
    if (!(next > 0) || !isFinite(next)) return system::logarithm(next);
    return system::logarithm(next) * value / (next - 1);
}

// Two to the power of the value, less one.
double powerLessOne(double value) {
    constexpr double LN2 = 0.693147180559945309417;
    const double power = system::twoToThe(value);
    if (power == 1) return value * LN2;
    if (value > 0.5 || value < -0.5) return power - 1;
    return (power - 1) * (value * LN2) / system::logarithm(power);
}

// What is left of a division, worked out bit by bit so that nothing is lost, with the lowest bits
// of the quotient.
double remainderOf(double a, double b, bool nearest, uint32_t& quotient) {
    quotient = 0;
    if (!isNumber(a) || !isNumber(b) || !isFinite(a) || b == 0) return fromBits(0xFFF8000000000000);
    if (!isFinite(b) || a == 0) return a;
    int up = exponentOf(a), down = exponentOf(b);
    uint64_t left = bitsOf(a) & REST, by = bitsOf(b) & REST;
    if (up) left |= 1ull << 52; else up = 1;
    if (down) by |= 1ull << 52; else down = 1;
    while (!(by >> 52)) {
        by <<= 1;
        down--;
    }
    if (up >= down) {
        for (; up > down; up--) {
            const bool fits = left >= by;
            if (fits) left -= by;
            quotient = quotient << 1 | uint32_t(fits);
            left <<= 1;
        }
        const bool fits = left >= by;
        if (fits) left -= by;
        quotient = quotient << 1 | uint32_t(fits);
    }
    double result = scaled(double(left), up - 1075);
    const double size = fromBits(bitsOf(b) & ~SIGN);
    bool other = false;
    if (nearest) {
        const double half = size / 2;
        if (result > half || (result == half && quotient & 1)) {
            result = size - result;
            quotient++;
            other = true;
        }
    }
    if ((bitsOf(a) >> 63) != uint64_t(other)) result = -result;
    return result;
}

double number(const State* state, uint32_t n) {
    double value;
    memcpy(&value, &state->media[(state->top + n) & 7], 8);
    return value;
}

void setNumber(State* state, uint32_t n, double value) { memcpy(&state->media[(state->top + n) & 7], &value, 8); }

void push(State* state, double value) {
    state->top = (state->top - 1) & 7;
    setNumber(state, 0, value);
}

void pop(State* state, double value) {
    state->top = (state->top + 1) & 7;
    setNumber(state, 0, value);
}

void toExtended(double value, uint8_t* to) {
    uint64_t bits, whole;
    memcpy(&bits, &value, 8);
    uint16_t top = uint16_t(bits >> 48 & 0x8000);
    const uint32_t exponent = bits >> 52 & 0x7FF;
    const uint64_t rest = bits & ((1ull << 52) - 1);
    if (exponent == 0x7FF) {
        whole = 1ull << 63 | rest << 11;
        top |= 0x7FFF;
    } else if (exponent) {
        whole = 1ull << 63 | rest << 11;
        top |= uint16_t(exponent - 1023 + 16383);
    } else if (rest) {
        const int up = __builtin_clzll(rest);
        whole = rest << up;
        top |= uint16_t(16383 - 1023 + 12 - up);
    } else {
        whole = 0;
    }
    memcpy(to, &whole, 8);
    memcpy(to + 8, &top, 2);
}

double fromExtended(const uint8_t* from) {
    uint64_t whole;
    uint16_t top;
    memcpy(&whole, from, 8);
    memcpy(&top, from + 8, 2);
    const int exponent = top & 0x7FFF;
    double value;
    if (exponent == 0x7FFF) {
        const uint64_t bits = 0x7FF0000000000000 | (whole << 1 >> 12) | uint64_t((whole & 0x7FF) != 0 && !(whole << 1 >> 12));
        memcpy(&value, &bits, 8);
    } else {
        value = scaled(double(whole), exponent - 16383 - 63);
    }
    return top & 0x8000 ? -value : value;
}

// ---- All 80 bits of the numbers, where they are more than a double holds ----

constexpr uint64_t NOT_EXACT = ~0ull;

// All 80 bits of what is in a place: those noted down for the double that is there, which may have
// been moved from another place, or else those of the double itself. The sign is that of the double.
void writeSlot(const State* state, uint32_t slot, uint8_t* to) {
    const uint64_t bits = state->media[slot];
    for (uint32_t n = 0; n < 8; n++) {
        const uint32_t other = (slot + n) & 7;
        if (state->exactOf[other] == NOT_EXACT || (state->exactOf[other] ^ bits) << 1) continue;
        memcpy(to, state->exact[other], 10);
        to[9] = uint8_t((to[9] & 0x7F) | (bits >> 63) << 7);
        return;
    }
    toExtended(fromBits(bits), to);
}

void loadSlot(State* state, uint32_t slot, const uint8_t* from) {
    state->media[slot] = bitsOf(fromExtended(from));
    // Noted down even where the double says the same: a place is looked at first for its own, and what
    // another one has for a double that is alike would be taken instead.
    state->exactOf[slot] = state->media[slot];
    memcpy(state->exact[slot], from, 10);
}

extended::Number numberOf(const uint8_t* from) {
    extended::Number n;
    memcpy(&n.mantissa, from, 8);
    memcpy(&n.top, from + 8, 2);
    return n;
}

void loadNumber(State* state, uint32_t slot, const extended::Number& n) {
    uint8_t bytes[10];
    memcpy(bytes, &n.mantissa, 8);
    memcpy(bytes + 8, &n.top, 2);
    loadSlot(state, slot, bytes);
}

extended::Number exactSlot(const State* state, uint32_t slot) {
    uint8_t bytes[10];
    writeSlot(state, slot, bytes);
    return numberOf(bytes);
}

constexpr uint32_t C0 = 0x100, C1 = 0x200, C2 = 0x400, C3 = 0x4000;

void remainder(State* state, bool nearest) {
    uint32_t quotient;
    setNumber(state, 0, remainderOf(number(state, 0), number(state, 1), nearest, quotient));
    state->status = (quotient & 4 ? C0 : 0) | (quotient & 2 ? C3 : 0) | (quotient & 1 ? C1 : 0);
}

void saveEnvironment(State* state, uint8_t* to) {
    // Whatever lies above the top is taken to be in use.
    uint32_t tags = 0;
    for (uint32_t n = 0; n < 8; n++) if (state->top == 0 || n < state->top) tags |= 3u << 2 * n;
    const uint32_t words[7] = {0xFFFF0000 | state->control, 0xFFFF0000 | state->status | state->top << 11, 0xFFFF0000 | tags, 0, 0, 0, 0xFFFF0000};
    memcpy(to, words, 28);
}

void loadEnvironment(State* state, const uint8_t* from) {
    uint32_t words[2];
    memcpy(words, from, 8);
    state->control = words[0] & 0xFFFF;
    state->status = words[1] & 0x4700;
    state->top = words[1] >> 11 & 7;
}

void saveAll(const State* state, uint8_t* to) {
    memset(to, 0, 160);
    const uint16_t status = uint16_t(state->status | state->top << 11);
    memcpy(to, &state->control, 2);
    memcpy(to + 2, &status, 2);
    for (uint32_t n = 0; n < 8; n++) if (state->top && n >= state->top) to[4] |= uint8_t(1 << n);
    memcpy(to + 24, &state->vectorControl, 4);
    const uint32_t mask = 0xFFFF;
    memcpy(to + 28, &mask, 4);
    for (uint32_t n = 0; n < 8; n++) writeSlot(state, (state->top + n) & 7, to + 32 + 16 * n);
}

// Arithmetic with all 80 bits: see EXACT_MATH.
void exactMath(State* state, uint32_t what) {
    const uint32_t row = what & 15, to = what >> 4 & 7, from = what >> 8 & 15;
    const extended::Number a = exactSlot(state, state->top & 7);
    extended::Number b, result;
    double other;
    if (from == 8) {
        other = fromBits(state->argument[1]);
        uint8_t bytes[10];
        toExtended(other, bytes);
        b = numberOf(bytes);
    } else {
        other = number(state, from);
        b = exactSlot(state, (state->top + from) & 7);
    }
    if (row == 2) {
        const int order = extended::compare(a, b);
        state->status = order == 2 ? C0 | C2 | C3 : order < 0 ? C0 : order ? 0 : C3;
        return;
    }
    extended::Number minusA = a, minusB = b;
    minusA.top ^= 0x8000;
    minusB.top ^= 0x8000;
    const uint32_t control = state->control;
    const double first = number(state, 0);
    bool done;
    double plain;
    switch (row) {
        case 0: done = extended::add(a, b, control, result); plain = first + other; break;
        case 1: done = extended::multiply(a, b, control, result); plain = first * other; break;
        case 4: done = extended::add(a, minusB, control, result); plain = first - other; break;
        case 5: done = extended::add(b, minusA, control, result); plain = other - first; break;
        case 6: done = extended::divide(a, b, control, result); plain = first / other; break;
        case 7: done = extended::divide(b, a, control, result); plain = other / first; break;
        default: done = extended::squareRoot(a, control, result); plain = __builtin_sqrt(first); break;
    }
    const uint32_t slot = (state->top + to) & 7;
    if (done) return loadNumber(state, slot, result);
    state->media[slot] = bitsOf(plain);
    state->exactOf[slot] = NOT_EXACT;
}

}  // namespace

void State::saveFloat(uint8_t* to) const {
    saveAll(this, to);
    memcpy(to + 160, vector, 256);
}

void State::loadFloat(const uint8_t* from) {
    uint16_t words[2];
    memcpy(words, from, 4);
    control = words[0];
    status = words[1] & 0x4700;
    top = words[1] >> 11 & 7;
    uint32_t mode;
    memcpy(&mode, from + 24, 4);
    setVectorControl(mode);
    for (uint32_t n = 0; n < 8; n++) loadSlot(this, (top + n) & 7, from + 32 + 16 * n);
    memcpy(vector, from + 160, 256);
}

void helpFloat(State* state, uint32_t what) {
    auto* const memory = reinterpret_cast<uint8_t*>(uintptr_t(state->argument[0]));
    if (what & EXACT_MATH) return exactMath(state, what);
    const double a = number(state, 0), b = number(state, 1);
    const uint32_t first = state->top & 7;
    switch (what) {
        case 0xE5: {
            uint32_t kind = !isNumber(a) ? C0 : !isFinite(a) ? C0 | C2 : a == 0 ? C3 : exponentOf(a) ? C2 : C2 | C3;
            if (state->top == 0) kind = C0 | C3;
            state->status = kind | (bitsOf(a) >> 63 ? C1 : 0);
            return;
        }
        case 0xF0: return setNumber(state, 0, powerLessOne(a));
        case 0xF1: return pop(state, b * logarithm2(a));
        case 0xF2:
            setNumber(state, 0, system::tangent(a));
            push(state, 1);
            state->status = 0;
            return;
        case 0xF3: return pop(state, system::angle(b, a));
        case 0xF4: {
            if (a == 0) {
                setNumber(state, 0, -__builtin_inf());
                return push(state, a);
            }
            if (!isFinite(a)) {
                setNumber(state, 0, __builtin_fabs(a));
                return push(state, a);
            }
            int exponent = exponentOf(a) - 1023;
            double part = a;
            if (exponent == -1023) {
                part *= fromBits(uint64_t(1023 + 60) << 52);
                exponent = exponentOf(part) - 1023 - 60;
            }
            setNumber(state, 0, exponent);
            return push(state, fromBits((bitsOf(part) & (SIGN | REST)) | 1023ull << 52));
        }
        case 0xF5: return remainder(state, true);
        case 0xF8: return remainder(state, false);
        case 0xF9: return pop(state, b * logarithmOfNext(a) * 1.44269504088896340736);
        case 0xFB:
            setNumber(state, 0, system::sine(a));
            push(state, system::cosine(a));
            state->status = 0;
            return;
        case 0xFD: {
            const double by = __builtin_trunc(b);
            if (!isNumber(b)) return setNumber(state, 0, b);
            return setNumber(state, 0, scaled(a, by > 5000 ? 5000 : by < -5000 ? -5000 : int(by)));
        }
        case 0xFE: setNumber(state, 0, system::sine(a)); state->status = 0; return;
        case 0xFF: setNumber(state, 0, system::cosine(a)); state->status = 0; return;
        case SAVE_ENVIRONMENT: return saveEnvironment(state, memory);
        case LOAD_ENVIRONMENT: return loadEnvironment(state, memory);
        case SAVE_FLOAT:
            saveEnvironment(state, memory);
            for (uint32_t n = 0; n < 8; n++) writeSlot(state, (state->top + n) & 7, memory + 28 + 10 * n);
            state->control = 0x37F;
            state->status = state->top = 0;
            return;
        case LOAD_FLOAT:
            loadEnvironment(state, memory);
            for (uint32_t n = 0; n < 8; n++) loadSlot(state, (state->top + n) & 7, memory + 28 + 10 * n);
            return;
        // Who stores all of a number takes it off the stack, so the note of it has served.
        case SAVE_EXTENDED:
            writeSlot(state, first, memory);
            state->exactOf[first] = NOT_EXACT;
            return;
        case LOAD_EXTENDED:
            state->top = (state->top - 1) & 7;
            return loadSlot(state, state->top, memory);
        case SAVE_WHOLE_EXACT: case CUT_WHOLE_EXACT: {
            const int64_t whole = extended::toWhole(exactSlot(state, first), what == CUT_WHOLE_EXACT ? 3 : state->control >> 10 & 3);
            memcpy(memory, &whole, 8);
            state->exactOf[first] = NOT_EXACT;
            return;
        }
        // The top has made room for it already.
        case LOAD_WHOLE_EXACT: return loadNumber(state, first, extended::ofWhole(int64_t(state->argument[0])));
        case SAVE_ALL: return state->saveFloat(memory);
        case SAVE_PARTS: case LOAD_PARTS: {
            // The same with a mask of the parts that are meant, and with the upper halves of AVX
            // at the end. What a part is where is told by the two ranges of each.
            static const uint16_t ranges[4][3] = {{0, 24, 1}, {24, 8, 2}, {32, 128, 1}, {160, 256, 2}};
            const uint32_t mask = uint32_t(state->gpr[0]) & 7;
            uint8_t all[512];
            uint64_t there;
            memcpy(&there, memory + 512, 8);
            state->saveFloat(all);
            if (what == SAVE_PARTS) {
                for (const auto& r : ranges) if (mask & r[2]) memcpy(memory + r[0], all + r[0], r[1]);
                if (mask & 4) memcpy(memory + 576, state->upper, sizeof(state->upper));
                there = (there & ~uint64_t(mask)) | mask;
                memcpy(memory + 512, &there, 8);
                return;
            }
            static const State fresh;
            uint8_t empty[512];
            fresh.saveFloat(empty);
            for (const auto& r : ranges) if (mask & r[2]) memcpy(all + r[0], (there & r[2] ? memory : empty) + r[0], r[1]);
            // The control of SSE is not part of what may be missing.
            if (mask & 6) memcpy(all + 24, memory + 24, 4);
            state->loadFloat(all);
            if (mask & 4 && there & 4) memcpy(state->upper, memory + 576, sizeof(state->upper));
            else if (mask & 4) memset(state->upper, 0, sizeof(state->upper));
            return;
        }
        case LOAD_ALL: return state->loadFloat(memory);
        case SAVE_DECIMAL: {
            uint64_t digits = uint64_t(__builtin_fabs(__builtin_nearbyint(a)));
            for (int n = 0; n < 9; n++) {
                memory[n] = uint8_t(digits % 10 | digits / 10 % 10 << 4);
                digits /= 100;
            }
            memory[9] = bitsOf(a) >> 63 ? 0x80 : 0;
            return;
        }
        case LOAD_DECIMAL: {
            uint64_t digits = 0;
            for (int n = 8; n >= 0; n--) digits = digits * 100 + uint64_t(memory[n] >> 4) * 10 + (memory[n] & 15);
            return push(state, memory[9] & 0x80 ? -double(digits) : double(digits));
        }
    }
}

}  // namespace cpu
