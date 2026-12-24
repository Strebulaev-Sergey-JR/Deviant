// Short pieces of x86 code made up at random. Both sides of the test make the same ones from the
// same number: an x86 processor runs them to tell what is right, and the translator has to agree.
#pragma once
#include <cstdint>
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

struct Case {
    std::vector<uint8_t> code;
    uint64_t gpr[16] = {};
    uint32_t flags = 0;
    uint32_t undefined = 0;  // flags that may come out either way
    uint64_t seed = 0;       // of the memory
    bool known = true;       // whether the reader knew every instruction
};

inline void fillData(uint64_t seed) {
    Random random{seed};
    auto* data = reinterpret_cast<uint64_t*>(uintptr_t(DATA));
    for (uint64_t n = 0; n < DATA_SIZE / 8; n++) data[n] = random.next();
}

inline uint64_t sumData() {
    uint64_t sum = 0;
    const auto* data = reinterpret_cast<const uint64_t*>(uintptr_t(DATA));
    for (uint64_t n = 0; n < DATA_SIZE / 8; n++) sum = (sum ^ data[n]) * 0x100000001B3ull + (sum >> 47);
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
        const int kind = int(random.below(20));
        if (kind == 0) division(c);
        const int count = 1 + int(random.below(6));
        for (int n = 0; n < count; n++) append(c, [this] { any(); });
        if (kind == 1) string(c);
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
                chooseSize(true);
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
                // Jumps over an instruction, or not.
                hasRex = false;
                put({0x70 | int(random.below(16)), 0});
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
