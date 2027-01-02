// Short pieces of x86 code made up at random. Both sides of the test make the same ones from the
// same number: an x86 processor runs them to tell what is right, and the translator has to agree.
#pragma once
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "../src/x86.h"

namespace test {

constexpr uint64_t CODE = 0x10000000, DATA = 0x20000000, DATA_SIZE = 0x1000;

struct Random {
    uint64_t state;
    uint64_t next() {
        uint64_t z = state += 0x9E3779B97F4A7C15ull;
        z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ z >> 27) * 0x94D049BB133111EBull;
        return z ^ z >> 31;
    }
    uint32_t below(uint32_t limit) { return uint32_t((next() >> 32) * limit >> 32); }
    bool one(uint32_t in) { return below(in) == 0; }
    // Numbers near the edges find more mistakes than others.
    uint64_t value() {
        switch (below(8)) {
            case 0: return below(4);
            case 1: return 0 - uint64_t(below(4));
            case 2: return 1ull << below(64);
            case 3: return (1ull << below(64)) - 1;
            default: return next();
        }
    }
};

// Fractions of all sorts, more of the ordinary ones than of the others.
inline double fraction(Random& r, bool ordinary) {
    static const double special[] = {0.0, -0.0, 1.0, -1.0, 0.5, 1.5, 2.5, -2.5, 1e-40, 1e-310, 3e9, -3e9, 2147483647.0, -2147483648.0, 1e20, -1e20, __builtin_inf(), -__builtin_inf(), __builtin_nan("")};
    switch (r.below(4)) {
        case 0: return ordinary ? special[r.below(8)] : special[r.below(19)];
        case 1: return double(int32_t(r.next()) >> r.below(31));
        default: {
            const uint64_t bits = (r.next() & ((1ull << 52) - 1)) | uint64_t(1023 - 30 + r.below(60)) << 52 | r.next() >> 63 << 63;
            double value;
            memcpy(&value, &bits, 8);
            return value;
        }
    }
}

inline void fillWith(Random& random, void* to, size_t size, int lane, bool ordinary) {
    auto* bytes = static_cast<uint8_t*>(to);
    for (size_t n = 0; n < size; n += lane ? size_t(lane) : 8) {
        const uint64_t whole = lane ? 0 : random.one(4) ? random.value() : random.next();
        const double wide = lane ? fraction(random, ordinary) : 0;
        const float narrow = float(wide);
        if (lane == 4) memcpy(bytes + n, &narrow, 4);
        else if (lane == 8) memcpy(bytes + n, &wide, 8);
        else memcpy(bytes + n, &whole, 8);
    }
}

struct Case {
    std::vector<uint8_t> code;
    uint64_t gpr[16] = {};
    uint32_t flags = 0;
    uint32_t undefined = 0;  // flags that may come out either way
    uint64_t seed = 0;       // of the memory
    // For those with vectors or fractions.
    bool vectors = false, media = false, fractions87 = false;
    int lane = 0;            // of the fractions, or 0 where every bit counts
    int resultLane = -1;
    bool rough = false;      // where only the first digits count
    uint32_t control = 0x1F80;
    alignas(16) uint8_t vector[16][16] = {}, upper[16][16] = {};
    bool avx = false;
    uint64_t mediaValue[8] = {};
    bool known = true;       // whether the reader knew every instruction
};

inline void fillData(const Case& c) {
    Random random{c.seed};
    auto* data = reinterpret_cast<uint64_t*>(uintptr_t(DATA));
    if (c.lane) return fillWith(random, data, DATA_SIZE, c.lane, c.fractions87);
    for (uint64_t n = 0; n < DATA_SIZE / 8; n++) data[n] = random.next();
}

inline bool isNan(uint32_t bits) { return (bits & 0x7FFFFFFF) > 0x7F800000; }
inline bool isNan(uint64_t bits) { return (bits & 0x7FFFFFFFFFFFFFFF) > 0x7FF0000000000000; }

// What is not a number counts the same whichever it is: processors differ in that.
inline uint64_t sumData(int lane) {
    uint64_t sum = 0;
    const auto* data = reinterpret_cast<const uint64_t*>(uintptr_t(DATA));
    for (uint64_t n = 0; n < DATA_SIZE / 8; n++) {
        uint64_t value = data[n];
        if (lane == 8 && isNan(value)) value = 1;
        if (lane == 4 && isNan(uint32_t(value))) value = (value & 0xFFFFFFFF00000000) | 1;
        if (lane == 4 && isNan(uint32_t(value >> 32))) value = uint32_t(value) | 1ull << 32;
        sum = (sum ^ value) * 0x100000001B3ull + (sum >> 47);
    }
    return sum;
}

inline uint32_t toHost(uint8_t flags) {
    using namespace cpu;
    return (flags & CF ? 1u : 0) | (flags & PF ? 4u : 0) | (flags & AF ? 16u : 0) | (flags & ZF ? 64u : 0) |
        (flags & SF ? 128u : 0) | (flags & OF ? 2048u : 0);
}

class Maker {
public:
    Maker(uint64_t seed, bool wide) : random{seed}, wide(wide) {}

    Case make() {
        Case c;
        const int registers = wide ? 16 : 8;
        for (int r = 0; r < registers; r++) c.gpr[r] = wide ? random.value() : uint32_t(random.value());
        c.gpr[3] = random.below(8);
        c.gpr[4] = DATA + 0xE00;
        c.gpr[6] = DATA + 0x400;
        c.gpr[7] = DATA + 0x800;
        c.flags = 2 | (uint32_t(random.next()) & 0x8D5);
        c.seed = random.next();
        undefined = 0;
        if (random.one(2)) {
            withVectors(c);
            c.undefined = toHost(undefined);
            return c;
        }
        const int kind = int(random.below(20));
        if (kind == 0) division(c);
        const int count = 1 + int(random.below(6));
        for (int n = 0; n < count; n++) append(c, [this] { any(); });
        if (kind == 1) string(c);
        if (kind == 2 || kind == 3) comparing(c);
        c.undefined = toHost(undefined);
        return c;
    }

private:
    Random random;
    bool wide;
    uint8_t undefined = 0;

    // The instruction being made.
    std::vector<uint8_t> prefixes, body;
    bool hasRex = false;
    uint8_t rex = 0;
    int size = 4;

    std::vector<uint8_t> finished() const {
        std::vector<uint8_t> all = prefixes;
        if (hasRex) all.push_back(uint8_t(0x40 | rex));
        all.insert(all.end(), body.begin(), body.end());
        return all;
    }

    template <class F> void append(Case& c, F write) {
        for (;;) {
            start();
            write();
            const std::vector<uint8_t> bytes = finished();
            // Several instructions may have been written, one jumping over the next.
            uint8_t now = undefined;
            size_t at = 0;
            bool good = true;
            while (at < bytes.size()) {
                const cpu::Instruction i = cpu::decode(bytes.data() + at, bytes.size() - at, CODE + c.code.size() + at, wide);
                if (i.op == cpu::Op::Unknown) {
                    c.known = false;
                    at = bytes.size();
                    break;
                }
                if (i.reads & now) good = false;
                if (at == 0 && !i.maybe) now &= uint8_t(~i.writes);
                now |= i.vague;
                at += i.length;
            }
            if (!good) continue;
            undefined = now;
            c.code.insert(c.code.end(), bytes.begin(), bytes.end());
            return;
        }
    }

    void start() {
        prefixes.clear();
        body.clear();
        rex = 0;
        hasRex = wide && random.one(2);
    }
    void put(std::initializer_list<int> bytes) {
        for (const int b : bytes) body.push_back(uint8_t(b));
    }
    void putNumber(int64_t value, int bytes) {
        for (int n = 0; n < bytes; n++) body.push_back(uint8_t(value >> 8 * n));
    }
    void putConstant() { putNumber(int64_t(random.value()), size == 8 ? 4 : size); }

    void chooseSize(bool bytes) {
        const int kinds = wide ? 4 : 3;
        size = 1 << random.below(uint32_t(kinds));
        if (size == 1 && !bytes) size = 4;
        if (size == 2) prefixes.push_back(0x66);
        if (size == 8) {
            hasRex = true;
            rex |= 8;
        }
    }

    // Only some registers are changed, since the others say where things are.
    int target(int bytes) {
        static const int whole[] = {0, 1, 2, 5}, parts[] = {0, 1, 2, 4, 5, 6};
        if (bytes == 1 && !hasRex) return parts[random.below(6)];
        if (hasRex && random.one(2)) return 8 + int(random.below(8));
        return whole[random.below(4)];
    }
    int source() { return int(random.below(hasRex ? 16 : 8)); }

    void modrm(int reg, int place, bool memory) {
        if (reg & 8) rex |= 4;
        reg &= 7;
        if (!memory) {
            if (place & 8) rex |= 1;
            return put({0xC0 | reg << 3 | (place & 7)});
        }
        const int base = random.one(2) ? 6 : 7;
        const int distance = int(random.below(200)) - 100;
        switch (random.below(5)) {
            case 0: return put({reg << 3 | base});
            case 1: put({0x40 | reg << 3 | base}); return putNumber(distance, 1);
            case 2: put({0x80 | reg << 3 | base}); return putNumber(distance, 4);
            case 3: put({0x44 | reg << 3, int(random.below(4)) << 6 | 3 << 3 | base}); return putNumber(distance, 1);
            default:
                // No base: a constant address, which 64-bit code writes in its own way.
                put({0x04 | reg << 3, 0x25});
                return putNumber(int64_t(DATA + 0x200 + random.below(100)), 4);
        }
    }
    // The register is changed, or the place is, or neither.
    void toRegister(std::initializer_list<int> opcode) {
        put(opcode);
        const bool memory = random.one(3);
        const int reg = target(size);
        modrm(reg, memory ? 0 : source(), memory);
    }
    void toPlace(std::initializer_list<int> opcode, int digit = -1, bool memoryOnly = false) {
        put(opcode);
        const bool memory = memoryOnly || random.one(3);
        const int reg = digit >= 0 ? digit : source();
        modrm(reg, target(size), memory);
    }
    bool maybeLock() {
        if (!random.one(4)) return false;
        prefixes.push_back(0xF0);
        return true;
    }

    void any() {
        switch (random.below(30)) {
            case 0: case 1: case 2: case 3: case 4: {
                chooseSize(true);
                const int op = int(random.below(8)) << 3 | (size > 1);
                if (random.one(2)) return toRegister({op | 2});
                const bool locked = op >> 3 != 7 && maybeLock();
                return toPlace({op}, -1, locked);
            }
            case 5: case 6: {
                chooseSize(true);
                const int op = int(random.below(8));
                if (random.one(4)) {
                    put({op << 3 | 4 | (size > 1)});
                    return putConstant();
                }
                const bool locked = op != 7 && maybeLock();
                const bool brief = size > 1 && random.one(2);
                toPlace({brief ? 0x83 : 0x80 | (size > 1)}, op, locked);
                return brief ? putNumber(int64_t(random.value()), 1) : putConstant();
            }
            case 7:
                if (random.one(4)) {
                    // A constant address, which is of full width in 64 bits.
                    chooseSize(true);
                    put({0xA0 | int(random.below(2)) << 1 | (size > 1)});
                    return putNumber(int64_t(DATA + random.below(uint32_t(DATA_SIZE - 8))), wide ? 8 : 4);
                }
                if (!wide && random.one(4)) {
                    // Addresses of 16 bits.
                    hasRex = false;
                    prefixes.push_back(0x67);
                    const int mod = int(random.below(3)), low = int(random.below(8));
                    put({0x8D, mod << 6 | int(random.below(3)) << 3 | low});
                    return putNumber(int64_t(random.value()), mod == 1 ? 1 : mod == 2 || low == 6 ? 2 : 0);
                }
                chooseSize(true);
                if (random.one(4)) {
                    // A check sum.
                    prefixes.push_back(0xF2);
                    put({0x0F, 0x38, 0xF0 | (size > 1)});
                    const bool memory = random.one(3);
                    const int reg = target(4);
                    return modrm(reg, memory ? 0 : source(), memory);
                }
                if (random.one(2)) return toPlace({0x84 | (size > 1)});
                toPlace({0xF6 | (size > 1)}, 0);
                return putConstant();
            case 8: {
                chooseSize(true);
                const bool locked = maybeLock();
                return toPlace({0xFE | (size > 1)}, int(random.below(2)), locked);
            }
            case 9: {
                chooseSize(true);
                const bool locked = maybeLock();
                return toPlace({0xF6 | (size > 1)}, 2 + int(random.below(2)), locked);
            }
            case 10: chooseSize(true); return toPlace({0xF6 | (size > 1)}, 4 + int(random.below(2)));
            case 11:
                chooseSize(false);
                if (random.one(2)) return toRegister({0x0F, 0xAF});
                if (random.one(2)) {
                    toRegister({0x6B});
                    return putNumber(int64_t(random.value()), 1);
                }
                toRegister({0x69});
                return putConstant();
            case 12: case 13: case 14: {
                chooseSize(true);
                const int op = int(random.below(8));
                switch (random.below(3)) {
                    case 0: toPlace({0xC0 | (size > 1)}, op); return putNumber(int64_t(random.below(40)), 1);
                    case 1: return toPlace({0xD0 | (size > 1)}, op);
                    default: return toPlace({0xD2 | (size > 1)}, op);
                }
            }
            case 15: {
                chooseSize(false);
                const bool right = random.one(2);
                // With 16 bits a longer shift has no defined result.
                if (size == 2 || random.one(2)) {
                    toPlace({0x0F, right ? 0xAC : 0xA4});
                    return putNumber(int64_t(random.below(size == 2 ? 17 : 70)), 1);
                }
                return toPlace({0x0F, right ? 0xAD : 0xA5});
            }
            case 16: case 17: {
                chooseSize(false);
                const int op = int(random.below(4));
                const bool locked = op > 0 && maybeLock();
                if (random.one(2)) {
                    toPlace({0x0F, 0xBA}, 4 + op, locked);
                    return putNumber(int64_t(random.value()), 1);
                }
                put({0x0F, 0xA3 | op << 3});
                // In memory the number reaches further than the operand, so a small one is taken.
                const bool memory = locked || random.one(3);
                // One after the other: compilers differ in which argument they work out first.
                const int number = memory ? 3 : source();
                return modrm(number, target(size), memory);
            }
            case 18: {
                chooseSize(false);
                const bool counts = random.one(2);
                if (counts) {
                    prefixes.push_back(0xF3);
                    static const int ops[] = {0xB8, 0xBC, 0xBD};
                    return toRegister({0x0F, ops[random.below(3)]});
                }
                // What 32 bits leave above them when there is nothing to find differs between processors.
                if (wide && size == 4) {
                    hasRex = true;
                    rex |= 8;
                    size = 8;
                }
                return toRegister({0x0F, random.one(2) ? 0xBC : 0xBD});
            }
            case 19: {
                chooseSize(false);
                const int half = int(random.below(2));
                put({0x0F, (random.one(2) ? 0xB6 : 0xBE) | half});
                const bool memory = random.one(3);
                const int reg = target(size);
                return modrm(reg, memory ? 0 : source(), memory);
            }
            case 20:
                chooseSize(true);
                switch (random.below(4)) {
                    case 0: return toRegister({0x8A | (size > 1)});
                    case 1: return toPlace({0x88 | (size > 1)});
                    case 2: toPlace({0xC6 | (size > 1)}, 0); return putConstant();
                    default: {
                        const int reg = target(size);
                        if (reg & 8) rex |= 1;
                        put({(size > 1 ? 0xB8 : 0xB0) | (reg & 7)});
                        return putNumber(int64_t(random.value()), size);
                    }
                }
            case 21:
                chooseSize(false);
                put({0x8D});
                return modrm(target(size), 0, true);
            case 22: {
                const int reg = target(4);
                if (reg & 8) rex |= 1;
                switch (random.below(5)) {
                    case 0: return put({0x50 | (reg & 7)});
                    case 1: return put({0x58 | (reg & 7)});
                    case 2: put({0x68}); size = 4; return putConstant();
                    case 3: put({0x6A}); return putNumber(int64_t(random.value()), 1);
                    default: rex &= ~1; put({0xFF}); return modrm(6, 0, true);
                }
            }
            case 23:
                if (random.one(2)) {
                    size = 1;
                    return toPlace({0x0F, 0x90 | int(random.below(16))}, 0);
                }
                chooseSize(false);
                return toRegister({0x0F, 0x40 | int(random.below(16))});
            case 24: {
                // Jumps over an instruction, or not. Some of them count down as they do.
                hasRex = false;
                const int how = random.one(4) ? 0xE0 | int(random.below(4)) : 0x70 | int(random.below(16));
                put({how, 0});
                const size_t from = body.size();
                static const int adds[] = {0xC0, 0xC1, 0xC2, 0xC5};
                put({0x81, adds[random.below(4)]});
                putNumber(int64_t(random.value()), 4);
                body[1] = uint8_t(body.size() - from);
                return;
            }
            case 25: chooseSize(false); return put({random.one(2) ? 0x98 : 0x99});
            case 26: {
                chooseSize(true);
                const bool locked = maybeLock();
                const int kind = int(random.below(3));
                if (kind == 0) put({0x86 | (size > 1)});
                else put({0x0F, (kind == 1 ? 0xB0 : 0xC0) | (size > 1)});
                const bool memory = locked || random.one(2);
                const int reg = target(size);
                return modrm(reg, target(size), memory);
            }
            case 27: {
                const int reg = target(4);
                size = 4;
                if (hasRex && random.one(2)) {
                    rex |= 8;
                    size = 8;
                }
                if (reg & 8) rex |= 1;
                return put({0x0F, 0xC8 | (reg & 7)});
            }
            case 28: {
                hasRex = false;
                static const int ops[] = {0xF5, 0xF8, 0xF9, 0x9E, 0x9F, 0x9C, 0x9D, 0xF5};
                const int op = ops[random.below(8)];
                // Flags from the stack could bring in ones that the system keeps for itself.
                if (op == 0x9D) return put({0x9C, 0x9D});
                return put({op});
            }
            default: {
                size = 4;
                maybeLock();
                put({0x0F, 0xC7});
                hasRex = false;
                return modrm(1, 0, true);
            }
        }
    }

    // Compares small numbers and asks for one thing about them. All flags are written anew then, so nobody
    // wants the others, and they need not be right.
    void comparing(Case& c) {
        for (uint32_t times = 1 + random.below(3); times; times--) {
            append(c, [this] {
                size = 1 << random.below(2);
                if (size == 2) prefixes.push_back(0x66);
                const int large = size > 1;
                const auto constant = [this] { putNumber(random.one(3) ? 0 : int64_t(random.value()), size); };
                switch (random.below(6)) {
                    case 0: toPlace({0x80 | large}, 7); return constant();
                    case 1: toPlace({0xF6 | large}, 0); return constant();
                    case 2: return toPlace({0x38 | large});
                    case 3: return toRegister({0x3A | large});
                    case 4: return toPlace({0x84 | large});
                    default: {
                        put({0x84 | large});
                        const int reg = target(size);
                        return modrm(reg, reg, false);
                    }
                }
            });
            append(c, [this] {
                size = 1;
                toPlace({0x0F, 0x90 | int(random.below(16))}, 0);
            });
            append(c, [this] {
                hasRex = false;
                put({0x81, 0xC0 | target(4)});
                putNumber(int64_t(random.value()), 4);
            });
        }
    }

    // The quotient has to fit, so what is divided is set up first.
    void division(Case& c) {
        append(c, [&] {
            hasRex = false;
            chooseSize(true);
            const bool isSigned = random.one(2);
            c.gpr[1] = random.value() | 16;
            // The smallest number divided by -1 does not fit, and neither does much by a small number.
            c.gpr[0] = random.value() >> 1;
            c.gpr[2] = 0;
            if (size == 1) {
                c.gpr[0] = random.below(isSigned ? 1000 : 2000);
                c.gpr[1] = 8 + random.below(100);
            }
            if (isSigned && size > 1) {
                c.gpr[0] &= (1ull << (8 * size - 1)) - 1;
                if (random.one(2)) {
                    c.gpr[0] = 0 - c.gpr[0] - (c.gpr[0] == 0);
                    c.gpr[2] = ~0ull;
                }
                c.gpr[1] = (random.next() >> 1 & ((1ull << (8 * size - 1)) - 1)) | 16;
                if (random.one(2)) c.gpr[1] = 0 - c.gpr[1];
            } else if (!isSigned && size > 1 && random.one(2)) {
                // An upper half that is smaller than what it is divided by still fits.
                c.gpr[1] = random.next() | 1ull << (8 * size - 1);
                c.gpr[2] = random.next() & ((1ull << (8 * size - 1)) - 1);
            }
            if (!wide) for (int r = 0; r < 3; r++) c.gpr[r] = uint32_t(c.gpr[r]);
            put({0xF6 | (size > 1)});
            modrm(isSigned ? 7 : 6, 1, false);
        });
    }

    // ---- Vectors ----

    int vectorRegister() { return int(random.below(hasRex ? 16 : 8)); }

    // Operands in memory have to lie at a multiple of 16.
    void place(int reg, int place, bool memory) {
        if (!memory) return modrm(reg, place, false);
        if (reg & 8) rex |= 4;
        const int distance = int(random.below(16)) * 16 - 128;
        put({0x80 | (reg & 7) << 3 | (random.one(2) ? 6 : 7)});
        putNumber(distance, 4);
    }
    void opcode(int prefix, int table, int code) {
        static const uint8_t bytes[] = {0, 0x66, 0xF3, 0xF2};
        if (prefix) prefixes.push_back(bytes[prefix]);
        put({0x0F});
        if (table) put({table});
        put({code});
    }
    template <class T, size_t N> T pick(const T (&list)[N]) { return list[random.below(uint32_t(N))]; }

    // On 16 bytes, or on the 8 of MMX, with every bit of the result known.
    void wholeVector(bool media) {
        static const uint8_t either[] = {0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x74, 0x75, 0x76,
            0xD1, 0xD2, 0xD3, 0xD4, 0xD5, 0xD8, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF, 0xE0, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE8,
            0xE9, 0xEA, 0xEB, 0xEC, 0xED, 0xEE, 0xEF, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF8, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE};
        static const uint8_t either38[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0x1C, 0x1D, 0x1E};
        static const uint8_t only[] = {0x6C, 0x6D, 0x54, 0x55, 0x56, 0x57, 0x14, 0x15};
        static const uint8_t only38[] = {0x10, 0x14, 0x15, 0x17, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x28, 0x29, 0x2B, 0x30, 0x31, 0x32,
            0x33, 0x34, 0x35, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF};
        static const uint8_t only3A[] = {0x0C, 0x0D, 0x0E, 0x0F, 0x21, 0x42, 0x44, 0x60, 0x61, 0x62, 0x63, 0xDF};
        const bool memory = random.one(4);
        const int prefix = media ? 0 : 1;
        size = 4;
        if (media) hasRex = false;
        const int to = vectorRegister(), from = vectorRegister();
        const auto constant = [&] { putNumber(int64_t(random.next()), 1); };
        switch (random.below(media ? 14 : 22)) {
            case 0: case 1: case 2: case 3: case 4: opcode(prefix, 0, pick(either)); return place(to, from, memory);
            case 5: case 6: opcode(prefix, 0x38, pick(either38)); return place(to, from, memory);
            case 7: case 8: {
                static const uint8_t kinds[] = {2, 4, 6}, wide[] = {2, 6, 3, 7};
                const int code = 0x71 + int(random.below(3));
                opcode(prefix, 0, code);
                modrm(code < 0x73 ? pick(kinds) : wide[random.below(media ? 2 : 4)], to, false);
                return putNumber(random.below(random.one(3) ? 70 : 20), 1);
            }
            case 9:
                opcode(media ? 0 : 1 + int(random.below(3)), 0, 0x70);
                place(to, from, memory);
                return constant();
            case 10: opcode(prefix, 0x3A, 0x0F); place(to, from, memory); return putNumber(random.below(40), 1);
            case 11: opcode(prefix, 0, 0xD7); return modrm(target(4), from, false);
            case 12: {
                // To and from general registers.
                const bool store = random.one(2);
                if (hasRex && random.one(2)) rex |= 8;
                opcode(prefix, 0, store ? 0x7E : 0x6E);
                return modrm(to, store ? target(4) : source(), memory);
            }
            case 13:
                if (random.one(2)) {
                    opcode(prefix, 0, 0xC4);
                    modrm(to, source(), memory);
                    return constant();
                }
                opcode(prefix, 0, 0xC5);
                modrm(target(4), from, false);
                return constant();
            case 14: {
                const int code = pick(only);
                opcode(code >= 0x60 || random.one(2), 0, code);
                return place(to, from, memory);
            }
            case 15: case 16: opcode(1, 0x38, pick(only38)); return place(to, from, memory);
            case 17: opcode(1, 0x3A, pick(only3A)); place(to, from, memory); return constant();
            case 18: {
                static const uint8_t codes[] = {0x14, 0x15, 0x16, 0x17, 0x20, 0x22};
                const int code = pick(codes);
                if (hasRex && random.one(2) && (code == 0x16 || code == 0x22)) rex |= 8;
                opcode(1, 0x3A, code);
                modrm(to, code < 0x20 ? target(4) : source(), memory);
                return constant();
            }
            case 19: opcode(random.one(2), 0, 0xC6); place(to, from, memory); return constant();
            default: return move(to, from, memory);
        }
    }

    void move(int to, int from, bool memory) {
        static const uint16_t moves[] = {0x010, 0x110, 0x210, 0x310, 0x011, 0x111, 0x211, 0x311, 0x028, 0x128, 0x029, 0x129, 0x16F, 0x26F,
            0x17F, 0x27F, 0x27E, 0x1D6, 0x012, 0x112, 0x212, 0x312, 0x016, 0x116, 0x216, 0x013, 0x113, 0x017, 0x117, 0x02B, 0x1E7, 0x3F0, 0x050, 0x150};
        const int code = pick(moves), low = code & 0xFF;
        opcode(code >> 8, 0, low);
        if (low == 0x50) return modrm(target(4), from, false);
        const bool only = code == 0x112 || code == 0x116 || low == 0x13 || low == 0x17 || low == 0x2B || low == 0xE7 || low == 0xF0;
        place(to, from, memory || only);
    }

    // On fractions, all of the same size.
    void fractionVector(int lane) {
        static const uint8_t arithmetic[] = {0x51, 0x58, 0x58, 0x59, 0x59, 0x5C, 0x5C, 0x5D, 0x5E, 0x5F};
        const bool wide = lane == 8, memory = random.one(4);
        const int all = wide ? 1 : 0, one = wide ? 3 : 2;
        const int to = vectorRegister(), from = vectorRegister();
        size = 4;
        const auto constant = [&](uint32_t limit) { putNumber(random.below(limit), 1); };
        switch (random.below(10)) {
            case 0: case 1: opcode(all, 0, pick(arithmetic)); return place(to, from, memory);
            case 2: case 3: case 4: case 5: opcode(one, 0, pick(arithmetic)); return place(to, from, memory);
            case 6: opcode(random.one(2) ? all : one, 0, 0xC2); place(to, from, memory); return constant(8);
            case 7: opcode(wide ? 1 : 3, 0, random.one(3) ? 0xD0 : 0x7C + int(random.below(2))); return place(to, from, memory);
            case 8: {
                const int code = random.one(3) ? 0x40 | int(wide) : random.one(2) ? 8 | int(wide) : 0x0A | int(wide);
                opcode(1, 0x3A, code);
                place(to, from, memory);
                return constant(code >= 0x40 ? 256 : 8);
            }
            default: opcode(all, 0, 0x2E | int(random.below(2))); return place(to, from, memory);
        }
    }

    // From one kind of number to another. Gives back what the result is made of.
    int conversion(bool wide) {
        static const uint16_t narrow[] = {0x05A, 0x25A, 0x15B, 0x25B, 0x22C, 0x22D, 0x05B, 0x22A, 0x32A, 0x2E6};
        static const uint16_t doubles[] = {0x15A, 0x35A, 0x1E6, 0x3E6, 0x32C, 0x32D};
        const int code = wide ? pick(doubles) : pick(narrow), low = code & 0xFF;
        const bool memory = random.one(4);
        size = 4;
        if (hasRex && random.one(2) && (low == 0x2A || low == 0x2C || low == 0x2D)) rex |= 8;
        opcode(code >> 8, 0, low);
        const int to = low == 0x2C || low == 0x2D ? target(4) : vectorRegister();
        const int from = low == 0x2A ? source() : vectorRegister();
        place(to, from, memory);
        return low == 0x5A ? wide ? 4 : 8 : 0;
    }

    // The x87 unit. `depth` is how many numbers are on its stack.
    int depth = 0;
    void memory87(int code, int digit) {
        put({code, 0x80 | digit << 3 | (random.one(2) ? 6 : 7)});
        putNumber(int(random.below(32)) * 8 - 128, 4);
    }
    void float87() {
        hasRex = false;
        size = 4;
        const int other = int(random.below(uint32_t(depth)));
        const auto status = [&] {
            put({0xDF, 0xE0, 0x25});
            putNumber(0x7D00, 4);
        };
        if (depth < 3 || (depth < 7 && random.one(5))) {
            depth++;
            switch (depth == 1 ? 7 : random.below(8)) {
                case 0: return put({0xD9, 0xE8});
                case 1: return put({0xD9, 0xEE});
                case 2: return memory87(0xDB, 0);
                case 3: return memory87(0xDF, 0);
                case 4: return put({0xD9, 0xC0 | int(random.below(uint32_t(depth - 1)))});
                default: return memory87(0xDD, 0);
            }
        }
        static const uint8_t operations[] = {0, 1, 4, 5, 6, 7};
        const int operation = pick(operations) << 3;
        switch (random.below(15)) {
            case 0: case 1: return put({0xD8, 0xC0 | operation | other});
            case 2: return put({0xDC, 0xC0 | operation | other});
            case 3: depth--; return put({0xDE, 0xC0 | operation | (other ? other : 1)});
            case 4: return memory87(0xDC, operation >> 3);
            case 5: return memory87(random.one(2) ? 0xDA : 0xDE, operation >> 3);
            case 6: {
                // It has other names too.
                static const int codes[] = {0xD9, 0xDD, 0xDF};
                const int code = pick(codes);
                return put({code, 0xC8 | other});
            }
            case 7: return put({0xD9, random.one(3) ? 0xFA : 0xE0 | int(random.below(2))});
            case 8:
                put({0xD8, 0xD0 | other});
                return status();
            case 9:
                depth--;
                put({0xDD, 0xE8 | other});
                return status();
            case 10: {
                // Compares, and then may take the other number.
                put({0xDB, 0xF0 | other});
                static const uint8_t rows[] = {0xC0, 0xC8, 0xD0, 0xD8};
                return put({0xDA | int(random.below(2)), pick(rows) | int(random.below(uint32_t(depth)))});
            }
            case 11: {
                // As a whole number, rounded in one of the four ways.
                const auto control = [&](int value) {
                    put({0xC7, 0x86});
                    putNumber(0x700, 4);
                    putNumber(value, 4);
                    put({0xD9, 0xAE});
                    putNumber(0x700, 4);
                };
                control(0x27F | int(random.below(4)) << 10);
                if (random.one(3)) {
                    put({0xD9, 0xFC});
                } else {
                    // To where no fractions are read from. A few bits written into a zero make a number so
                    // small that what is divided by it fits into 80 bits, but not into a double.
                    static const uint8_t codes[] = {0xDB, 0xDF, 0xDF};
                    const uint32_t which = random.below(3);
                    put({codes[which], 0x86 | (which == 2 ? 7 : 3) << 3});
                    putNumber(0x710 + 8 * int(random.below(16)), 4);
                    depth--;
                }
                return control(0x27F);
            }
            case 12: put({0xD9, 0xE4}); return status();
            case 14:
                // With all digits to memory and back. Only what comes back is looked at.
                put({0xDB, 0xBE});
                putNumber(0x700, 4);
                put({0xDB, 0xAE});
                putNumber(0x700, 4);
                for (int n = 0; n < 12; n += 4) {
                    put({0xC7, 0x86});
                    putNumber(0x700 + n, 4);
                    putNumber(0, 4);
                }
                return;
            case 13:
                if (random.one(2)) {
                    // Rounds the number by storing it and loading it again, and leaves a whole one there.
                    const int code = random.one(2) ? 0xD9 : 0xDD, base = random.one(2) ? 6 : 7;
                    const int distance = int(random.below(32)) * 8 - 128;
                    const auto at = [&](int first, int digit) {
                        put({first, 0x80 | digit << 3 | base});
                        putNumber(distance, 4);
                    };
                    at(code, random.one(2) ? 3 : 2);
                    if (body[1] >> 3 & 1) {
                        at(code, 0);
                    } else {
                        // It is there twice then.
                        at(code, 0);
                        put({0xDE, 0xC1});
                    }
                    return at(0xDD, 2);
                }
                [[fallthrough]];
            default: depth--; return memory87(0xDD, 3);
        }
    }

    // Numbers with more bits than a double holds, which have to come out to the last one: whole ones of
    // 64 bits, and fractions of 80 as they are loaded and stored. The unit is asked for all of them,
    // and to round in one of the four ways. Leaves the stack as empty as it found it.
    void exact87() {
        hasRex = false;
        const auto at = [this](int first, int digit, int where) {
            put({first, 0x86 | digit << 3});
            putNumber(where, 4);
        };
        const auto word = [&](int where, uint32_t value) {
            at(0xC7, 0, where);
            putNumber(value, 4);
        };
        const auto control = [&](uint32_t value) {
            word(0x700, value);
            at(0xD9, 5, 0x700);
        };
        // Added, multiplied, subtracted both ways and divided both ways, each taking one off the stack.
        static const int operations[] = {0xC1, 0xC9, 0xE1, 0xE9, 0xF1, 0xF9};
        control(0x37F | random.below(4) << 10);
        if (random.one(2)) {
            const int operation = int(random.below(7));  // 6 is the root
            const bool pair = operation < 6;
            uint64_t first = random.next();
            first = first >> random.below(40) | 1;
            // There is no root of what is below zero.
            if (!pair) first = first >> 1 | 1;
            if (pair && random.one(2)) first = 0 - first;
            uint64_t second = random.next();
            second = second >> random.below(40) | 1;
            if (random.one(2)) second = 0 - second;
            // Numbers that lie close together are alike as doubles.
            if (random.one(3)) second = first + 2 * random.below(3);
            word(0x710, uint32_t(first));
            word(0x714, uint32_t(first >> 32));
            at(0xDF, 5, 0x710);
            if (!pair) {
                put({0xD9, 0xFA});
            } else {
                word(0x718, uint32_t(second));
                word(0x71C, uint32_t(second >> 32));
                at(0xDF, 5, 0x718);
                if (random.one(3)) {
                    put({0xD8, 0xD1, 0xDF, 0xE0, 0x25});
                    putNumber(0x7D00, 4);
                }
                put({0xDE, operations[operation]});
            }
            if (random.one(2)) at(0xDF, 7, 0x720);
            else at(0xDB, 7, 0x720);
        } else {
            for (int n = 0; n < 2; n++) {
                uint64_t mantissa = random.next() | 1ull << 63;
                // Some of them a double holds as well.
                if (random.one(4)) mantissa &= ~0x7FFull;
                uint32_t top = 16383 - 40 + random.below(80);
                top |= random.below(2) << 15;
                word(0x730 + 16 * n, uint32_t(mantissa));
                word(0x734 + 16 * n, uint32_t(mantissa >> 32));
                word(0x738 + 16 * n, top);
            }
            at(0xDB, 5, 0x730);
            const int kind = int(random.below(5));
            if (kind == 1) put({0xD9, 0xE0 | int(random.below(2))});
            if (kind == 2) put({0xD9, 0xC0, 0xDD, 0xD9});  // a copy, and back
            if (kind == 3) put({0xD9, 0xE8, 0xD9, 0xC9});  // one more, and the two change places
            if (kind == 4) {
                at(0xDB, 5, 0x740);
                put({0xDE, operations[random.below(6)]});
            }
            at(0xDB, 7, 0x720);
            if (kind == 3) put({0xDD, 0xD8});
        }
        control(0x27F);
    }

    // ---- AVX ----

    // Compilers choose for themselves in which order arguments are worked out, but not inside of
    // braces, and the same cases have to come out everywhere.
    struct Operands {
        int reg, other;
        bool memory;
    };
    struct Form {
        int prefix, table, code;
        bool twice, both;
        int first;
        bool memoryOnly = false;
    };
    void modrm(const Operands& o) { modrm(o.reg, o.other, o.memory); }

    // Puts the new prefix in the place of the old ones. What names the operands is there already.
    void vex(const Form& f) {
        const auto [prefix, table, code, twice, both, first, memoryOnly] = f;
        const int last = (~first & 15) << 3 | int(both) << 2 | prefix;
        std::vector<uint8_t> all;
        if (!table && !twice && !(rex & 3) && random.one(2)) {
            all = {0xC5, uint8_t((rex & 4 ? 0 : 0x80) | last)};
        } else {
            const int which = table == 0x38 ? 2 : table == 0x3A ? 3 : 1;
            all = {0xC4, uint8_t((~rex & 7) << 5 | which), uint8_t(int(twice) << 7 | last)};
        }
        all.push_back(uint8_t(code));
        body.insert(body.begin(), all.begin(), all.end());
        rex = 0;
        hasRex = false;
    }
    int anyVector() { return int(random.below(wide ? 16 : 8)); }
    int anyOf(int registers) { return int(random.below(uint32_t(registers))); }
    // `reg`, `first` and `from` are vectors.
    void three(const Form& f) {
        modrm({anyVector(), anyVector(), f.memoryOnly || random.one(4)});
        vex(f);
    }
    int general(bool changed) {
        hasRex = wide;
        return changed ? target(8) : source();
    }

    void wideWhole(Case& c) {
        static const uint8_t plain[] = {0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x74, 0x75, 0x76,
            0xD1, 0xD2, 0xD3, 0xD4, 0xD5, 0xD8, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF, 0xE0, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE8,
            0xE9, 0xEA, 0xEB, 0xEC, 0xED, 0xEE, 0xEF, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF8, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE,
            0x54, 0x55, 0x56, 0x57, 0x14, 0x15};
        static const uint8_t plain38[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0x0C, 0x0D, 0x28, 0x29, 0x2B, 0x37, 0x38, 0x39, 0x3A, 0x3B,
            0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x45, 0x46, 0x47, 0xDC, 0xDD, 0xDE, 0xDF};
        static const uint8_t alone38[] = {0x1C, 0x1D, 0x1E, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x17,
            0x0E, 0x0F, 0x18, 0x58, 0x59, 0x78, 0x79};
        const bool both = random.one(2);
        const auto constant = [&] { putNumber(int64_t(random.next()), 1); };
        size = 4;
        switch (random.below(24)) {
            case 0: case 1: case 2: case 3: {
                const int code = pick(plain);
                return three({code >= 0x60 || random.one(2), 0, code, false, both, anyVector()});
            }
            case 4: case 5: case 6: {
                const int code = pick(plain38);
                return three({1, 0x38, code, (code == 0x45 || code == 0x47) && random.one(2), both && code < 0xDC, anyVector()});
            }
            case 7: case 8: return three({1, 0x38, pick(alone38), false, both, 0});
            case 9: {
                static const uint8_t halves[] = {0x16, 0x36, 0x19, 0x1A, 0x5A};
                const int code = pick(halves);
                const bool lone = code != 0x16 && code != 0x36;
                return three({1, 0x38, code, false, true, lone ? 0 : anyVector(), code == 0x1A || code == 0x5A});
            }
            case 10: case 11: {
                static const uint8_t codes[] = {0x0F, 0x0E, 0x0C, 0x0D, 0x02, 0x42, 0x04, 0x05};
                const int code = pick(codes);
                three({1, 0x3A, code, false, both, code == 4 || code == 5 ? 0 : anyVector()});
                return code == 0x0F ? putNumber(random.below(40), 1) : constant();
            }
            case 12: case 13: {
                static const uint8_t codes[] = {0x06, 0x46, 0x00, 0x01, 0x18, 0x38, 0x19, 0x39};
                const int code = pick(codes);
                const bool lone = code < 2 || (code & 15) == 9;
                three({1, 0x3A, code, code < 2, true, lone ? 0 : anyVector()});
                return constant();
            }
            case 14:
                three({1, 0x3A, 0x4A + anyOf(3), false, both, anyVector()});
                return putNumber(anyVector() << 4, 1);
            case 15: {
                static const uint8_t kinds[] = {2, 4, 6}, wideKinds[] = {2, 6, 3, 7};
                const int code = 0x71 + anyOf(3);
                modrm({code < 0x73 ? pick(kinds) : pick(wideKinds), anyVector(), false});
                vex({1, 0, code, false, both, anyVector()});
                return putNumber(random.below(random.one(3) ? 70 : 20), 1);
            }
            case 16: {
                // Shuffles, with a prefix that tells of what.
                if (random.one(2)) three({1 + anyOf(3), 0, 0x70, false, both, 0});
                else three({anyOf(2), 0, 0xC6, false, both, anyVector()});
                return constant();
            }
            case 17: case 18: {
                static const uint16_t moves[] = {0x010, 0x110, 0x011, 0x111, 0x26F, 0x27F, 0x212, 0x312, 0x216, 0x3F0};
                const int code = pick(moves);
                return three({code >> 8, 0, code & 0xFF, false, both, 0, code == 0x3F0});
            }
            case 19: {
                static const uint16_t moves[] = {0x210, 0x310, 0x211, 0x311, 0x012, 0x112, 0x016, 0x116, 0x013, 0x113, 0x017, 0x117, 0x27E, 0x1D6};
                const int code = pick(moves), low = code & 0xFF;
                const bool scalar = low == 0x10 || low == 0x11, memory = low == 0x13 || low == 0x17 || code == 0x112 || code == 0x116 || random.one(2);
                const bool lone = low == 0x13 || low == 0x17 || low == 0x7E || low == 0xD6 || (scalar && memory);
                modrm({anyVector(), anyVector(), memory});
                return vex({code >> 8, 0, low, false, false, lone ? 0 : anyVector()});
            }
            case 20: {
                // To general registers, and from there.
                switch (random.below(5)) {
                    case 0: modrm({general(true), anyVector(), false}); return vex({1, 0, 0xD7, false, both, 0});
                    case 1: modrm({general(true), anyVector(), false}); return vex({anyOf(2), 0, 0x50, false, both, 0});
                    case 2: modrm({anyVector(), general(false), random.one(3)}); return vex({1, 0, 0x6E, wide && random.one(2), false, 0});
                    case 3: {
                        static const uint8_t codes[] = {0x20, 0x22, 0x21};
                        const int code = pick(codes);
                        const bool memory = random.one(3);
                        modrm({anyVector(), code == 0x21 ? anyVector() : general(false), memory});
                        vex({1, 0x3A, code, code == 0x22 && wide && random.one(2), false, anyVector()});
                        return constant();
                    }
                    default: {
                        const int code = 0x14 + anyOf(4);
                        modrm({anyVector(), general(true), random.one(3)});
                        vex({1, 0x3A, code, code == 0x16 && wide && random.one(2), false, 0});
                        return constant();
                    }
                }
            }
            case 21: {
                static const uint8_t codes[] = {0x41, 0xDB, 0x60, 0x61, 0x62, 0x63, 0xDF, 0x44};
                const int code = pick(codes);
                three({1, code == 0x41 || code == 0xDB ? 0x38 : 0x3A, code, false, false, code == 0x44 ? anyVector() : 0});
                return code == 0x41 || code == 0xDB ? void() : constant();
            }
            case 22:
                if (random.one(3)) {
                    put({0xC5, 0xF8 | int(both) << 2, 0x77});
                    hasRex = false;
                    return;
                } else {
                    static const uint8_t codes[] = {0x2C, 0x2D, 0x2E, 0x2F, 0x8C, 0x8E};
                    const int code = pick(codes);
                    return three({1, 0x38, code, code >= 0x8C && random.one(2), both, anyVector(), true});
                }
            default: return gather(c, both);
        }
    }

    // Three different registers, and the one with the places made small first.
    void gather(Case& c, bool both) {
        const int count = wide ? 16 : 8, to = anyVector(), places = (to + 1 + anyOf(count - 2)) % count;
        int mask = anyVector();
        while (mask == to || mask == places) mask = anyVector();
        const bool far = random.one(2);
        modrm({2, places, false});
        vex({1, 0, far ? 0x73 : 0x72, false, true, places});
        putNumber(far ? 58 : 26, 1);
        const std::vector<uint8_t> before = body;
        body.clear();
        rex = (to & 8 ? 4 : 0) | (places & 8 ? 2 : 0);
        const int scale = anyOf(4), base = random.one(2) ? 6 : 7;
        put({0x44 | (to & 7) << 3, scale << 6 | (places & 7) << 3 | base});
        putNumber(anyOf(100), 1);
        vex({1, 0x38, 0x90 | int(far) | anyOf(2) << 1, random.one(2), both, mask});
        body.insert(body.begin(), before.begin(), before.end());
        (void)c;
    }

    void wideFractions(int lane) {
        const bool both = random.one(2), twice = lane == 8;
        const int all = twice ? 1 : 0, one = twice ? 3 : 2;
        static const uint8_t arithmetic[] = {0x58, 0x58, 0x59, 0x59, 0x5C, 0x5C, 0x5D, 0x5E, 0x5F};
        size = 4;
        switch (random.below(12)) {
            case 0: case 1: return three({all, 0, pick(arithmetic), false, both, anyVector()});
            case 2: case 3: return three({one, 0, random.one(6) ? 0x51 : pick(arithmetic), false, false, anyVector()});
            case 4: case 5: case 6: case 7: {
                static const uint8_t rows[] = {0x90, 0xA0, 0xB0};
                const int kind = 6 + anyOf(10);
                return three({1, 0x38, pick(rows) | kind, twice, kind >= 8 && kind & 1 ? false : both, anyVector()});
            }
            case 8: {
                const bool scalar = random.one(3);
                three({scalar ? one : all, 0, 0xC2, false, !scalar && both, anyVector()});
                return putNumber(random.below(32), 1);
            }
            case 9:
                if (random.one(3)) return three({all, 0, 0x51, false, both, 0});
                return three({twice ? 1 : 3, 0, random.one(3) ? 0xD0 : 0x7C + anyOf(2), false, both, anyVector()});
            case 10: {
                const int code = random.one(3) ? 0x40 | int(twice) : random.one(2) ? 8 | int(twice) : 0x0A | int(twice);
                three({1, 0x3A, code, false, code != 0x41 && (code & 0x4A) != 0x0A && both, code == 8 || code == 9 ? 0 : anyVector()});
                return putNumber(random.below(code >= 0x40 ? 256 : 8), 1);
            }
            default: return three({all, 0, 0x2E | anyOf(2), false, false, 0});
        }
    }

    int wideConversion(bool twice) {
        static const uint16_t narrow[] = {0x05A, 0x15B, 0x25B, 0x05B, 0x2E6, 0x25A, 0x22C, 0x22D, 0x22A, 0x32A, 0x31D, 0x31D};
        static const uint16_t doubles[] = {0x15A, 0x1E6, 0x3E6, 0x35A, 0x32C, 0x32D};
        const int code = twice ? pick(doubles) : pick(narrow), low = code & 0xFF;
        size = 4;
        if (low == 0x1D) {
            three({1, 0x3A, 0x1D, false, random.one(2), 0});
            putNumber(random.below(8), 1);
            return 0;
        }
        const bool scalar = code == 0x25A || code == 0x35A || low == 0x2C || low == 0x2D || low == 0x2A;
        const int to = low == 0x2C || low == 0x2D ? general(true) : anyVector();
        const int from = low == 0x2A ? general(false) : anyVector();
        modrm({to, from, random.one(4)});
        vex({code >> 8, 0, low, wide && (low & 0xF0) == 0x20 && random.one(2), !scalar && random.one(2), code == 0x25A || code == 0x35A || low == 0x2A ? anyVector() : 0});
        return low == 0x5A ? twice ? 4 : 8 : 0;
    }

    // Those on single bits of general registers.
    void singleBits() {
        const bool twice = wide && random.one(2), memory = random.one(3);
        const int to = general(true), from = general(false);
        size = twice ? 8 : 4;
        switch (random.below(9)) {
            case 0: modrm({to, from, memory}); return vex({0, 0x38, 0xF2, twice, false, general(false)});
            case 1: {
                modrm({1 + anyOf(3), from, memory});
                return vex({0, 0x38, 0xF3, twice, false, general(true)});
            }
            case 2: modrm({to, from, memory}); return vex({0, 0x38, 0xF5, twice, false, general(false)});
            case 3: modrm({to, from, memory}); return vex({2 + anyOf(2), 0x38, 0xF5, twice, false, general(false)});
            case 4: modrm({to, from, memory}); return vex({3, 0x38, 0xF6, twice, false, general(true)});
            case 5: case 6: case 7: modrm({to, from, memory}); return vex({anyOf(4), 0x38, 0xF7, twice, false, general(false)});
            default:
                modrm({to, from, memory});
                vex({3, 0x3A, 0xF0, twice, false, 0});
                return putNumber(random.below(256), 1);
        }
    }

    void withAvx(Case& c) {
        c.vectors = c.avx = true;
        const uint32_t kind = random.below(16);
        c.lane = kind < 8 ? 0 : kind & 1 ? 8 : 4;
        Random values{random.next()};
        fillWith(values, c.vector, wide ? 256 : 128, c.lane, false);
        fillWith(values, c.upper, wide ? 256 : 128, c.lane, false);
        c.resultLane = c.lane;
        if (c.lane && kind >= 14) {
            append(c, [&] { c.resultLane = wideConversion(c.lane == 8); });
            return;
        }
        if (!c.lane && random.one(30)) {
            c.resultLane = 4;
            append(c, [&] { three({1, 0x38, 0x13, false, random.one(2), 0}); });
            return;
        }
        const int count = 1 + int(random.below(c.lane ? 4 : 6));
        for (int n = 0; n < count; n++) append(c, [&] {
            const uint32_t which = random.below(12);
            if (c.lane) return wideFractions(c.lane);
            if (which == 0) return wholeVector(false);
            if (which == 1) return any();
            if (which < 4) return singleBits();
            wideWhole(c);
        });
    }

    void withVectors(Case& c) {
        if (random.one(2)) return withAvx(c);
        c.vectors = true;
        const uint32_t kind = random.below(20);
        if (kind < 8) {
            c.media = kind < 2;
        } else if (kind < 17) {
            c.lane = kind & 1 ? 8 : 4;
        } else {
            c.fractions87 = true;
            c.lane = 8;
        }
        Random values{random.next()};
        fillWith(values, c.vector, wide ? 256 : 128, c.lane, c.fractions87);
        fillWith(values, c.mediaValue, sizeof(c.mediaValue), 0, false);
        if (c.lane && !c.fractions87) {
            if (random.one(4)) c.control |= random.below(4) << 13;
            if (random.one(8)) c.control |= 0x8040;
        }
        const int count = 1 + int(random.below(c.lane ? 4 : 8));
        if (c.fractions87) {
            depth = 0;
            if (random.one(4)) append(c, [this] { exact87(); });
            else for (int n = 0; n < count * 2 + 3; n++) append(c, [this] { float87(); });
            while (depth) append(c, [this] { hasRex = false; depth--; memory87(0xDD, 3); });
        } else if (c.lane && kind < 11) {
            int lane = 0;
            append(c, [&] { lane = conversion(c.lane == 8); });
            c.resultLane = lane;
        } else if (c.lane == 4 && random.one(12)) {
            c.rough = true;
            append(c, [&] {
                size = 4;
                const int code = 0x52 | int(random.below(2));
                opcode(random.one(2) ? 0 : 2, 0, code);
                const int to = vectorRegister();
                place(to, vectorRegister(), false);
            });
        } else if (c.lane) {
            for (int n = 0; n < count; n++) append(c, [&] { fractionVector(c.lane); });
        } else {
            for (int n = 0; n < count; n++) append(c, [&] {
                if (!c.media && random.one(4)) any();
                else wholeVector(c.media);
            });
        }
        if (c.resultLane < 0) c.resultLane = c.lane;
    }

    void string(Case& c) {
        // A constant count, since the instructions before may have left anything there.
        append(c, [&] {
            hasRex = false;
            put({0xB9});
            putNumber(int64_t(random.below(40)), 4);
        });
        if (random.one(3)) append(c, [&] { hasRex = false; put({0xFD}); });
        if (random.one(3)) {
            // The two places close together, so that they overlap.
            append(c, [&] { hasRex = false; put({0xBE}); putNumber(int64_t(DATA + 0x800 + random.below(80)) - 40, 4); });
        }
        append(c, [&] {
            hasRex = false;
            const int kind = int(random.below(3));
            if (kind) prefixes.push_back(uint8_t(0xF1 + kind));
            chooseSize(true);
            static const int ops[] = {0xA4, 0xA6, 0xAA, 0xAC, 0xAE};
            put({ops[random.below(5)] | (size > 1)});
        });
    }
};

}  // namespace test
