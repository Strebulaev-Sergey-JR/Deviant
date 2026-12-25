// AVX, AVX2, FMA and the instructions on general registers that came with them.
//
// A register of 256 bits is two of 128 here: the lower half is where SSE has it, and the upper one
// stays in memory with the state. Nearly all instructions do the same to both halves, so what is
// written for SSE is written twice.
#include "registers.h"
#include "translator.h"

namespace cpu {

namespace {

using A = Assembler;
constexpr uint32_t half(uint32_t word) { return word & ~A::FULL; }
// Free while no single number waits.
constexpr int R0 = WAITING, R1 = WAITING + 1, R2 = WAITING + 2, R3 = WAITING + 3;

}  // namespace

// ---- Upper halves ----

int Translator::upperOf(int reg, int spare) {
    if (cleared >> reg & 1) vzero(spare);
    else ldrQ(spare, STATE, FIELD(upper) + 16 * reg);
    return spare;
}

void Translator::setUpper(int reg, int from) {
    strQ(from, STATE, FIELD(upper) + 16 * reg);
    cleared &= ~(1u << reg);
}

void Translator::clearUpper(int reg) {
    if (cleared >> reg & 1) return;
    str(3, ZR, STATE, FIELD(upper) + 16 * reg);
    str(3, ZR, STATE, FIELD(upper) + 16 * reg + 8);
    cleared |= 1u << reg;
}

void Translator::clearUppers() {
    const uint32_t all = options.wide ? 0xFFFF : 0xFF;
    if ((cleared & all) == all) return;
    vzero(V0);
    for (int r = 0; r < (options.wide ? 16 : 8); r += 2) stpQ(V0, V0, STATE, FIELD(upper) + 16 * r);
    cleared |= all;
}

// Makes a register the same as another, which may not be asked for as a whole any more after this.
void Translator::become(int reg, int from) {
    forgetLow(reg);
    used[reg] = used[from];
    if (reg != from) vmov(reg, from);
}

// ---- What SSE has as well ----

void Translator::lanes(const Instruction& i) {
    const int low = i.code & 0xFF, table = i.code & (M38 | M3A), prefix = i.code & 0x300, d = i.to.reg;
    const bool shifts = !table && ((low >= 0xD1 && low <= 0xD3) || low == 0xE1 || low == 0xE2 || (low >= 0xF1 && low <= 0xF3));
    const bool compares = (!table && (low == 0x2E || low == 0x2F)) || (table == M3A && low >= 0x60 && low <= 0x63);
    const bool changes = i.to.kind == Operand::Vector && !compares;
    Instruction part = i;
    part.op = Op::Vector;

    // Those that are a single instruction here need no register to be copied before.
    const bool logic = low == 0x54 || low == 0x56 || low == 0x57;
    const bool fractions = !table && !logic && (low == 0x14 || low == 0x15 || (low >= 0x50 && low < 0x60) || low == 0x7C);
    const uint32_t word = i.first >= 0 && changes && i.size == 16 ? oneForOne(fractions ? i.code : table | low) : 0;
    if (word) {
        if (word == EOR && i.from.kind == Operand::Vector && i.from.reg == i.first) {
            left = 4;
            forgetLow(d);
            vzero(d);
            return clearUpper(d);
        }
        if (!i.both) {
            const int b = from(i, 16, V0), a = whole(i.first);
            forgetLow(d);
            v3(word, d, a, b);
            return clearUpper(d);
        }
        settleAll();
        int b = V0;
        if (i.from.kind == Operand::Memory) {
            ldpQ(V0, R1, wholePlace(i), 0);
        } else {
            b = i.from.reg;
            upperOf(b, R1);
        }
        upperOf(i.first, R0);
        v3(word, R0, R0, R1);
        v3(word, d, i.first, b);
        return setUpper(d, R0);
    }

    if (shifts) {
        // The count is the same for both halves.
        settleAll();
        if (i.from.kind == Operand::Memory) from(i, 16, R2);
        else vmov(R2, i.from.reg);
        part.from = {Operand::Vector, int8_t(R2)};
    }
    if (i.both) {
        settleAll();
        Instruction above = part;
        if (i.first >= 0) upperOf(i.first, R0);
        if (changes) above.to = {Operand::Vector, int8_t(R0)};
        if (above.from.kind == Operand::Vector && !shifts) above.from.reg = int8_t(upperOf(i.from.reg, R1));
        above.address.offset += 16;
        if (table == M3A && low == 0x0C) above.immediate >>= 4;
        if (table == M3A && low == 0x0D) above.immediate >>= 2;
        if (!table && low == 0xC6 && prefix) above.immediate >>= 2;
        vector(above);
    }
    if (i.first >= 0 && i.first != d && changes) {
        if (part.from.kind == Operand::Vector && part.from.reg == d) {
            vmov(V0, whole(d));
            part.from.reg = V0;
        }
        become(d, whole(i.first));
    }
    vector(part);
    if (table == M3A && !(low & 1) && low >= 0x60) clearUpper(0);
    if (!changes) return;
    if (i.both) setUpper(d, R0);
    else clearUpper(d);
}

// Two multiplied and a third added. The digits tell which of the operands is which.
void Translator::fusedVector(const Instruction& i) {
    const int row = i.code >> 4 & 15, kind = i.code & 15, d = i.to.reg, a = i.first;
    const bool wide = i.twice;
    const int log = wide ? 3 : 2;
    if (i.size < 16) {
        const int c = from(i, i.size, V0), x = lowOf(a, i.size), own = lowOf(d, i.size), to = newLow(d, i.size);
        // Of madd, msub, nmadd and nmsub.
        static const int kinds[4] = {0, 3, 1, 2};
        const int which = kinds[(kind - 8) >> 1];
        if (row == 9) fused(wide, which, to, own, c, x);
        else if (row == 0xA) fused(wide, which, to, x, own, c);
        else fused(wide, which, to, x, c, own);
        return clearUpper(d);
    }
    settleAll();
    const auto work = [&](int to, int first, int c) {
        const int x = row == 9 ? to : first, y = row == 0xA ? to : c, z = row == 9 ? first : row == 0xA ? c : to;
        const bool less = kind >= 0xC;
        if (kind == 6 || kind == 7 || kind == 0xA || kind == 0xE) v2(misc(1, 2 | wide, 0x0F), V1, z);
        else vmov(V1, z);
        // Every second one is added after all.
        if (kind == 6 || kind == 7) for (int n = kind == 6 ? 1 : 0; n < 16 >> log; n += 2) moveLane(log, V1, n, z, n);
        v3(same(0, (less ? 2 : 0) | int(wide), 0x19), V1, x, y);
        vmov(to, V1);
    };
    if (i.both) {
        int c = V0;
        if (i.from.kind == Operand::Memory) {
            ldpQ(V0, R1, wholePlace(i), 0);
        } else {
            c = i.from.reg;
            upperOf(c, R1);
        }
        upperOf(d, R0);
        work(R0, upperOf(a, R2), R1);
        work(d, a, c);
        return setUpper(d, R0);
    }
    work(d, a, from(i, 16, V0));
    clearUpper(d);
}

void Translator::compareAs(int to, int a, int b, bool wide, int kind) {
    const uint32_t equal = same(0, wide, 0x1C), atLeast = same(1, wide, 0x1C), greater = same(1, 2 | wide, 0x1C);
    switch (kind & 15) {
        case 0: return v3(equal, to, a, b);
        case 1: return v3(greater, to, b, a);
        case 2: return v3(atLeast, to, b, a);
        case 4: v3(equal, to, a, b); return vnot(to, to);
        case 5: v3(greater, to, b, a); return vnot(to, to);
        case 6: v3(atLeast, to, b, a); return vnot(to, to);
        case 9: v3(atLeast, to, a, b); return vnot(to, to);
        case 10: v3(greater, to, a, b); return vnot(to, to);
        case 11: return vzero(to);
        case 13: return v3(atLeast, to, a, b);
        case 14: return v3(greater, to, a, b);
        case 15: return repeatByte(to, 0xFF);
        default: {
            // Whether both are numbers at all.
            v3(equal, V2, a, a);
            v3(equal, V3, b, b);
            v3(AND, V3, V3, V2);
            if ((kind & 15) == 8 || (kind & 15) == 12) {
                v3(equal, V2, a, b);
                v3(ORN, V3, V2, V3);
            }
            return (kind & 15) == 3 || (kind & 15) == 12 ? vnot(to, V3) : vmov(to, V3);
        }
    }
}

// ---- What is new ----

void Translator::wideVector(const Instruction& i) {
    const int low = i.code & 0xFF, d = i.to.reg, a = i.first, imm = int(i.immediate) & 0xFF;
    const bool both = i.both;
    if (i.code == 0x77) {
        if (both) {
            for (int r = 0; r < (options.wide ? 16 : 8); r++) {
                forgetLow(r);
                vzero(r);
            }
        }
        return clearUppers();
    }
    const int table = i.code & (M38 | M3A), prefix = i.code & 0x300;
    if (table == M38 && low >= 0x96 && low <= 0xBF && (low & 15) >= 6) return fusedVector(i);

    // Both halves of an operand that is a register or in memory.
    const auto halves = [&](int& below, int& above, int spareBelow, int spareAbove) {
        below = spareBelow;
        above = spareAbove;
        if (i.from.kind == Operand::Memory) return ldpQ(below, above, wholePlace(i), 0);
        below = i.from.reg;
        upperOf(i.from.reg, above);
    };
    // Does the same to both halves: `work` gets where to, the first operand and the second one.
    // Where to is never an operand.
    const auto each = [&](const std::function<void(int, int, int, bool)>& work) {
        settleAll();
        if (both) {
            int below, above;
            halves(below, above, V0, R1);
            work(R2, a >= 0 ? upperOf(a, R0) : R0, above, true);
            work(R3, a >= 0 ? a : V0, below, false);
            vmov(d, R3);
            return setUpper(d, R2);
        }
        const int b = from(i, 16, V0);
        work(R3, a >= 0 ? a : V0, b, false);
        vmov(d, R3);
        clearUpper(d);
    };

    switch (i.code) {
        // Loads, stores and moves of all of it.
        case 0x10: case 0x10 | P66: case 0x28: case 0x28 | P66: case 0x6F | P66: case 0x6F | PF3: case 0xF0 | PF2: case M38 | P66 | 0x2A:
            if (!both) break;
            settleAll();
            if (i.from.kind == Operand::Memory) {
                ldpQ(V0, R0, wholePlace(i), 0);
                vmov(d, V0);
            } else {
                upperOf(i.from.reg, R0);
                if (d != i.from.reg) vmov(d, i.from.reg);
            }
            return setUpper(d, R0);
        case 0x11: case 0x11 | P66: case 0x29: case 0x29 | P66: case 0x2B: case 0x2B | P66: case 0x7F | P66: case 0x7F | PF3: case 0xE7 | P66:
            if (!both) break;
            settleAll();
            upperOf(i.from.reg, R0);
            if (i.to.kind == Operand::Memory) return stpQ(i.from.reg, R0, wholePlace(i), 0);
            if (d != i.from.reg) vmov(d, i.from.reg);
            return setUpper(d, R0);

        case 0xC2: case 0xC2 | P66: {
            const bool wide = prefix;
            return each([&](int to, int x, int y, bool) { compareAs(to, x, y, wide, imm); });
        }
        case 0xC2 | PF3: case 0xC2 | PF2: {
            const int b = from(i, i.size, V0), x = lowOf(a, i.size);
            compareAs(V1, x, b, prefix == PF2, imm);
            become(d, whole(a));
            lowTo(newLow(d, i.size), V1, i.size);
            return clearUpper(d);
        }

        // A bit of each number.
        case 0x50: case 0x50 | P66: case 0xD7 | P66: {
            if (!both) break;
            settleAll();
            Instruction part = i;
            part.op = Op::Vector;
            part.from.reg = int8_t(upperOf(i.from.reg, R0));
            vector(part);
            mov(false, T3, HOST[d]);
            part.from.reg = i.from.reg;
            vector(part);
            return orr(false, HOST[d], HOST[d], T3, LSL, low == 0xD7 ? 16 : prefix ? 2 : 4);
        }

        // From one kind of number to another, where the size changes.
        case 0x5A: case 0xE6 | PF3: {
            if (!both) break;
            settleAll();
            const int s = from(i, 16, V0);
            if (low == 0x5A) {
                v2(misc(0, 1, 0x17), R0, s);
                v2(half(misc(0, 1, 0x17)), d, s);
            } else {
                lengthen(true, 2, R0, s, true);
                v2(misc(0, 1, 0x1D), R0, R0);
                lengthen(true, 2, d, s);
                v2(misc(0, 1, 0x1D), d, d);
            }
            return setUpper(d, R0);
        }
        case 0x5A | P66: case 0xE6 | P66: case 0xE6 | PF2: {
            if (!both) break;
            settleAll();
            int below, above;
            halves(below, above, V0, R1);
            if (low == 0x5A) {
                v2(half(misc(0, 1, 0x16)), R0, below);
                v2(misc(0, 1, 0x16), R0, above);
            } else {
                if (prefix == PF2) {
                    v2(misc(1, 3, 0x19), R2, below);
                    v2(misc(1, 3, 0x19), R1, above);
                    below = R2;
                }
                doublesToWholes(R0, below);
                doublesToWholes(R3, above);
                moveLane(3, R0, 1, R3, 0);
            }
            vmov(d, R0);
            return clearUpper(d);
        }
        case M38 | P66 | 0x13: {
            settleAll();
            const int s = from(i, i.size, V0);
            if (both) v2(0x4E217800, R0, s);
            v2(0x0E217800, d, s);
            return both ? setUpper(d, R0) : clearUpper(d);
        }
        case M3A | P66 | 0x1D: {
            settleAll();
            const bool turns = !(imm & 4);
            if (turns) {
                // The two bits that choose the rounding are the other way round here.
                readRounding(T1);
                movImm(T2, (imm & 1) << 1 | (imm >> 1 & 1));
                mov(true, T3, T1);
                bfi(true, T3, T2, 22, 2);
                writeRounding(T3);
            }
            v2(0x0E216800, V1, i.from.reg);
            if (both) v2(0x4E216800, V1, upperOf(i.from.reg, R0));
            if (turns) writeRounding(T1);
            if (i.to.kind == Operand::Memory) {
                const Place at = place(i, i.size);
                return strV(logOf(i.size), V1, at.base, at.offset);
            }
            vmov(d, V1);
            return clearUpper(d);
        }
        case M38 | P66 | 0x20: case M38 | P66 | 0x21: case M38 | P66 | 0x22: case M38 | P66 | 0x23: case M38 | P66 | 0x24:
        case M38 | P66 | 0x25: case M38 | P66 | 0x30: case M38 | P66 | 0x31: case M38 | P66 | 0x32: case M38 | P66 | 0x33:
        case M38 | P66 | 0x34: case M38 | P66 | 0x35: {
            if (!both) break;
            settleAll();
            const int s = from(i, 2 * i.size, R1);
            Instruction part = i;
            part.op = Op::Vector;
            ext(R2, s, s, i.size);
            part.from = {Operand::Vector, int8_t(R2)};
            part.to.reg = int8_t(R0);
            vector(part);
            part.from.reg = int8_t(s);
            part.to.reg = int8_t(d);
            vector(part);
            return setUpper(d, R0);
        }

        // One number, or one half, everywhere.
        case M38 | P66 | 0x18: {
            const int s = from(i, i.size, V0);
            forgetLow(d);
            if (i.size == 16) vmov(d, s);
            else repeatLane(logOf(i.size), d, s, 0);
            return both ? setUpper(d, d) : clearUpper(d);
        }

        // Halves that change their places.
        case M3A | P66 | 0x06: {
            settleAll();
            const Reg base = i.from.kind == Operand::Memory ? wholePlace(i) : ZR;
            const auto choose = [&](int to, int which) {
                if (which & 8) return vzero(to);
                if (!(which & 2)) return which & 1 ? void(upperOf(a, to)) : vmov(to, a);
                if (base != ZR) return ldrQ(to, base, which & 1 ? 16 : 0);
                return which & 1 ? void(upperOf(i.from.reg, to)) : vmov(to, i.from.reg);
            };
            choose(R0, imm & 15);
            choose(R1, imm >> 4);
            vmov(d, R0);
            return setUpper(d, R1);
        }
        case M3A | P66 | 0x18: {
            settleAll();
            const int b = from(i, 16, V0);
            if (imm & 1) {
                vmov(R0, b);
                if (d != a) vmov(d, a);
            } else {
                upperOf(a, R0);
                if (d != b) vmov(d, b);
            }
            return setUpper(d, R0);
        }
        case M3A | P66 | 0x19: {
            settleAll();
            const int s = imm & 1 ? upperOf(i.from.reg, R0) : i.from.reg;
            if (i.to.kind == Operand::Memory) {
                const Place at = place(i, 16);
                return strQ(s, at.base, at.offset);
            }
            if (d != s) vmov(d, s);
            return clearUpper(d);
        }
        case M3A | P66: {
            settleAll();
            if (i.from.kind == Operand::Memory) {
                ldpQ(R0, R1, wholePlace(i), 0);
            } else {
                vmov(R0, i.from.reg);
                upperOf(i.from.reg, R1);
            }
            const auto pair = [&](int to, int places) {
                repeatLane(3, to, R0 + (places >> 1 & 1), places & 1);
                if ((places >> 2) != (places & 3)) moveLane(3, to, 1, R0 + (places >> 3 & 1), places >> 2 & 1);
            };
            pair(R2, imm >> 4);
            pair(d, imm & 15);
            return setUpper(d, R2);
        }
        case M38 | P66 | 0x16: {
            settleAll();
            if (i.from.kind == Operand::Memory) {
                ldpQ(R2, R3, wholePlace(i), 0);
            } else {
                vmov(R2, i.from.reg);
                upperOf(i.from.reg, R3);
            }
            placesOfBytes(V2, V3);
            const auto pick = [&](int to, int places) {
                constant(V1, 7, 0);
                v3(AND, V1, V1, places);
                v3(same(0, 2, 0x13), V1, V1, V2);
                v3(same(0, 2, 0x10), V1, V1, V3);
                lookUpTwo(to, R2, V1);
            };
            pick(R0, upperOf(a, R1));
            pick(d, a);
            return setUpper(d, R0);
        }
        case M38 | P66 | 0x0C:
            placesOfBytes(V2, V3);
            return each([&](int to, int x, int y, bool) {
                constant(V1, 3, 0);
                v3(AND, V1, V1, y);
                v3(same(0, 2, 0x13), V1, V1, V2);
                v3(same(0, 2, 0x10), V1, V1, V3);
                lookUp(to, x, V1);
            });
        case M38 | P66 | 0x0D:
            return each([&](int to, int x, int y, bool) {
                vshl(3, to, y, 62);
                vshr(true, 3, to, to, 63);
                repeatLane(3, V1, x, 0);
                repeatLane(3, V2, x, 1);
                v3(BSL, to, V2, V1);
            });
        case M3A | P66 | 0x05:
            return each([&](int to, int, int y, bool above) {
                const int places = above ? imm >> 2 : imm;
                switch (places & 3) {
                    case 0: return repeatLane(3, to, y, 0);
                    case 1: return ext(to, y, y, 8);
                    case 2: return vmov(to, y);
                    default: return repeatLane(3, to, y, 1);
                }
            });
        case M3A | P66 | 0x4A: case M3A | P66 | 0x4B: case M3A | P66 | 0x4C: {
            const int log = low == 0x4A ? 2 : low == 0x4B ? 3 : 0;
            return each([&](int to, int x, int y, bool above) {
                v2(misc(0, log, 0x0A), to, above ? upperOf(i.mask, V1) : i.mask);
                v3(BSL, to, y, x);
            });
        }

        // Every number by a count of its own.
        case M38 | P66 | 0x45: case M38 | P66 | 0x47: {
            const int log = i.twice ? 3 : 2;
            return each([&](int to, int x, int y, bool) {
                if (log == 3) {
                    movImm(T0, 63);
                    fill(3, V2, T0);
                } else {
                    constant(V2, 31, 0);
                }
                v3(same(1, log, 6), V3, y, V2);
                if (low == 0x45) v2(misc(1, log, 0x0B), V1, y);
                v3(same(1, log, 8), to, x, low == 0x45 ? V1 : y);
                v3(BIC, to, to, V3);
            });
        }
        case M38 | P66 | 0x46:
            return each([&](int to, int x, int y, bool) {
                constant(V2, 31, 0);
                v3(same(1, 2, 0x0D), V1, y, V2);
                v2(misc(1, 2, 0x0B), V1, V1);
                v3(same(0, 2, 8), to, x, V1);
            });

        // Whether all of the bits, or all of the signs, are of one kind.
        case M38 | P66 | 0x0E: case M38 | P66 | 0x0F: case M38 | P66 | 0x17: {
            settleAll();
            int below, above = R1;
            if (both) halves(below, above, V0, R1);
            else below = from(i, 16, V0);
            v3(AND, V1, d, below);
            v3(BIC, V2, below, d);
            if (both) {
                upperOf(d, R0);
                v3(AND, V3, R0, above);
                v3(ORR, V1, V1, V3);
                v3(BIC, V3, above, R0);
                v3(ORR, V2, V2, V3);
            }
            if (low != 0x17) {
                const int log = low == 0x0E ? 2 : 3;
                vshr(false, log, V1, V1, (8 << log) - 1);
                vshr(false, log, V2, V2, (8 << log) - 1);
            }
            return testFlags(V1, V2);
        }

        // Memory that is only looked at where a number asks for it, and what is as rare.
        case M38 | P66 | 0x8C: case M38 | P66 | 0x8E: case M38 | P66 | 0x90: case M38 | P66 | 0x91: {
            settleAll();
            const Reg where = wholePlace(i);
            str(3, where, STATE, FIELD(argument));
            const bool store = low == 0x8E;
            help(helpWide, uint32_t(low) | uint32_t(store ? i.from.reg : d) << 8 | uint32_t(a) << 12 | uint32_t(i.mask) << 16 |
                uint32_t(i.kind & 3) << 20 | uint32_t(both) << 22 | uint32_t(i.twice) << 23 | uint32_t(options.wide) << 24);
            if (!store) cleared &= ~(1u << d);
            if (low >= 0x90) cleared &= ~(1u << a);
            return;
        }
        case M3A | P66 | 0x42: {
            if (!both) break;
            settleAll();
            int below, above;
            halves(below, above, V0, R1);
            strQ(below, STATE, FIELD(operand));
            strQ(above, STATE, FIELD(spare));
            help(helpWide, uint32_t(low) | uint32_t(d) << 8 | uint32_t(a) << 12 | uint32_t(imm) << 16);
            cleared &= ~(1u << d);
            return;
        }
    }
    lanes(i);
}

// What turns the number of a word into those of its bytes: times the first, plus the second.
void Translator::placesOfBytes(int times, int plus) {
    movImm(T0, 0x04040404);
    fill(2, times, T0);
    movImm(T0, 0x03020100);
    fill(2, plus, T0);
}

// ---- General registers ----

void Translator::bits(const Instruction& i) {
    const int size = i.size, count = 8 * size;
    const bool x = size == 8;
    Place at{};
    const Reg value = get(i, i.from, size, T0, at), to = HOST[i.to.reg], first = i.first >= 0 ? HOST[i.first] : ZR;
    switch (i.code) {
        case M38 | 0xF2:
            logic(x, 0, T2, value, first, LSL, 0, true);
            flagsOf(T2, size);
            return mov(x, to, T2);
        case M38 | 0xF3:
            // The lowest one taken away, everything up to it, or it alone.
            if (i.kind == 3) {
                sub(x, T2, ZR, value);
                and_(x, T2, T2, value);
            } else {
                addSubImm(x, true, false, T2, value, 1);
                logic(x, i.kind == 1 ? 0 : 2, T2, T2, value);
            }
            cmp(x, value, ZR);
            cset(T3, i.kind == 3 ? NE : EQ);
            flagsOf(T2, size, T3);
            return mov(x, to, T2);
        case M38 | 0xF5: {
            ubfx(false, T1, first, 0, 8);
            movImm(T3, ~0ull);
            shiftBy(x, LSL, T3, T3, T1);
            logic(x, 0, T2, value, T3, LSL, 0, true);
            addSubImm(false, true, true, ZR, T1, uint32_t(count));
            csel(x, T2, value, T2, HS);
            cset(T3, HS);
            flagsOf(T2, size, T3);
            return mov(x, to, T2);
        }
        case M38 | 0xF7: {
            ubfx(false, T1, first, 0, 8);
            ubfx(false, T3, first, 8, 8);
            shiftBy(x, LSR, T2, value, T1);
            addSubImm(false, true, true, ZR, T1, uint32_t(count));
            csel(x, T2, ZR, T2, HS);
            movImm(T4, ~0ull);
            shiftBy(x, LSL, T4, T4, T3);
            logic(x, 0, T4, T2, T4, LSL, 0, true);
            addSubImm(false, true, true, ZR, T3, uint32_t(count));
            csel(x, T2, T2, T4, HS);
            flagsOf(T2, size);
            return mov(x, to, T2);
        }
        case M38 | P66 | 0xF7: return shiftBy(x, LSL, to, value, first);
        case M38 | PF3 | 0xF7: return shiftBy(x, ASR, to, value, first);
        case M38 | PF2 | 0xF7: return shiftBy(x, LSR, to, value, first);
        case M38 | PF2 | 0xF6:
            // The half that is wanted most comes last, in case both go to one register.
            if (x) {
                mul(true, T2, value, HOST[2]);
                mulHigh(false, T3, value, HOST[2]);
            } else {
                mulLong(false, T2, value, HOST[2]);
                lsr(true, T3, T2, 32);
            }
            mov(x, first, T2);
            return mov(x, to, T3);
        case M3A | PF2 | 0xF0: return extr(x, to, value, value, int(i.immediate) & (count - 1));
        case M38 | PF3 | 0xF5: case M38 | PF2 | 0xF5:
            mov(x, T1, first);
            mov(x, T2, value);
            str(3, T1, STATE, FIELD(argument));
            str(3, T2, STATE, FIELD(argument) + 8);
            help(helpBits, (i.code & 0x300) == PF2);
            return ldr(3, to, STATE, FIELD(result));
    }
    leave(Stop::Unknown, i.pc);
}

}  // namespace cpu
