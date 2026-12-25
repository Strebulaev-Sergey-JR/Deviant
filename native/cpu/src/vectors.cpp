// Vector instructions: MMX and SSE up to 4.2.
#include "registers.h"
#include "translator.h"

namespace cpu {

namespace {

using A = Assembler;
constexpr uint32_t half(uint32_t word) { return word & ~A::FULL; }

// Fractions, of 32 or 64 bits each.
constexpr uint32_t plus(bool wide) { return A::same(0, wide, 0x1A); }
constexpr uint32_t minus(bool wide) { return A::same(0, 2 | wide, 0x1A); }
constexpr uint32_t times(bool wide) { return A::same(1, wide, 0x1B); }
constexpr uint32_t over(bool wide) { return A::same(1, wide, 0x1F); }
constexpr uint32_t pairs(bool wide) { return A::same(1, wide, 0x1A); }
constexpr uint32_t equal(bool wide) { return A::same(0, wide, 0x1C); }
constexpr uint32_t atLeast(bool wide) { return A::same(1, wide, 0x1C); }
constexpr uint32_t greater(bool wide) { return A::same(1, 2 | wide, 0x1C); }
constexpr uint32_t root(bool wide) { return A::misc(1, 2 | wide, 0x1F); }
constexpr uint32_t toWholeWord(bool wide) { return A::misc(0, 2 | wide, 0x1B); }
constexpr uint32_t fromWhole(bool wide) { return A::misc(0, wide, 0x1D); }
constexpr uint32_t asSet(bool wide) { return A::misc(1, 2 | wide, 0x19); }
constexpr uint32_t shorten(int log) { return A::misc(0, log, 0x12); }
constexpr uint32_t shortenSigned(int log) { return A::misc(0, log, 0x14); }
constexpr uint32_t shortenToUnsigned(int log) { return A::misc(1, log, 0x12); }

}  // namespace

// Those that are a single instruction here too, with the operands in the same order.
uint32_t Translator::oneForOne(int code) {
    switch (code) {
        case 0x60: return A::mix(0, A::ZIP1);
        case 0x61: return A::mix(1, A::ZIP1);
        case 0x62: return A::mix(2, A::ZIP1);
        case 0x6C: case 0x14 | P66: return A::mix(3, A::ZIP1);
        case 0x14: return A::mix(2, A::ZIP1);
        case 0x68: return A::mix(0, A::ZIP2);
        case 0x69: return A::mix(1, A::ZIP2);
        case 0x6A: return A::mix(2, A::ZIP2);
        case 0x6D: case 0x15 | P66: return A::mix(3, A::ZIP2);
        case 0x15: return A::mix(2, A::ZIP2);
        case 0x64: case 0x65: case 0x66: return A::same(0, code - 0x64, 6);
        case 0x74: case 0x75: case 0x76: return A::same(1, code - 0x74, 0x11);
        case 0xD4: return A::same(0, 3, 0x10);
        case 0xD5: return A::same(0, 1, 0x13);
        case 0xD8: case 0xD9: return A::same(1, code & 1, 5);
        case 0xDA: return A::same(1, 0, 0x0D);
        case 0xDB: case 0x54: return A::AND;
        case 0xDC: case 0xDD: return A::same(1, code & 1, 1);
        case 0xDE: return A::same(1, 0, 0x0C);
        case 0xE0: return A::same(1, 0, 2);
        case 0xE3: return A::same(1, 1, 2);
        case 0xE8: case 0xE9: return A::same(0, code & 1, 5);
        case 0xEA: return A::same(0, 1, 0x0D);
        case 0xEB: case 0x56: return A::ORR;
        case 0xEC: case 0xED: return A::same(0, code & 1, 1);
        case 0xEE: return A::same(0, 1, 0x0C);
        case 0xEF: case 0x57: return A::EOR;
        case 0xF8: case 0xF9: case 0xFA: case 0xFB: return A::same(1, code & 3, 0x10);
        case 0xFC: case 0xFD: case 0xFE: return A::same(0, code & 3, 0x10);
        case M38 | 0x01: case M38 | 0x02: return A::same(0, code & 3, 0x17);
        case M38 | 0x29: return A::same(1, 3, 0x11);
        case M38 | 0x37: return A::same(0, 3, 6);
        case M38 | 0x38: return A::same(0, 0, 0x0D);
        case M38 | 0x39: return A::same(0, 2, 0x0D);
        case M38 | 0x3A: return A::same(1, 1, 0x0D);
        case M38 | 0x3B: return A::same(1, 2, 0x0D);
        case M38 | 0x3C: return A::same(0, 0, 0x0C);
        case M38 | 0x3D: return A::same(0, 2, 0x0C);
        case M38 | 0x3E: return A::same(1, 1, 0x0C);
        case M38 | 0x3F: return A::same(1, 2, 0x0C);
        case M38 | 0x40: return A::same(0, 2, 0x13);
        case 0x58: return plus(false);
        case 0x58 | P66: return plus(true);
        case 0x59: return times(false);
        case 0x59 | P66: return times(true);
        case 0x5C: return minus(false);
        case 0x5C | P66: return minus(true);
        case 0x5E: return over(false);
        case 0x5E | P66: return over(true);
        case 0x7C | P66: return pairs(true);
        case 0x7C | PF2: return pairs(false);
        default: return 0;
    }
}

// ---- Numbers that wait ----

void Translator::settle(int reg) {
    if (waiting[reg] < 0) return;
    moveLane(logOf(waitingSize[reg]), reg, 0, waiting[reg], 0);
    waiting[reg] = -1;
}

void Translator::settleAll() {
    for (int r = 0; r < 16; r++) settle(r);
}

int Translator::whole(int reg) {
    settle(reg);
    return reg;
}

int Translator::lowOf(int reg, int size) {
    if (waiting[reg] < 0) return reg;
    if (waitingSize[reg] >= size) return waiting[reg];
    return whole(reg);
}

// What the operands of the same instruction were given before stays intact until this is written.
int Translator::newLow(int reg, int size, int keep) {
    left = used[reg];
    if (used[reg] <= size) {
        left = uint8_t(size);
        forgetLow(reg);
        return reg;
    }
    if (waiting[reg] >= 0 && waitingSize[reg] > size) settle(reg);
    if (waiting[reg] < 0) {
        int owner[WAITERS] = {-1, -1, -1, -1};
        for (int r = 0; r < 16; r++) if (waiting[r] >= 0) owner[waiting[r] - WAITING] = r;
        // The same place each time if it can be, so that a loop ends the way it starts.
        int place = -1;
        for (int n = 0; n < WAITERS; n++) if (owner[n] < 0 && WAITING + n != keep && (place < 0 || n == reg % WAITERS)) place = n;
        while (place < 0) {
            nextWaiter = (nextWaiter + 1) % WAITERS;
            if (WAITING + nextWaiter == keep) continue;
            place = nextWaiter;
            settle(owner[place]);
        }
        waiting[reg] = WAITING + place;
    }
    waitingSize[reg] = size;
    return waiting[reg];
}

void Translator::forgetLow(int reg) { waiting[reg] = -1; }

void Translator::lowTo(int to, int from, int size) {
    if (to < 16) moveFloat(size == 8, to, from);
    else vmov(to, from);
}

int Translator::from(const Instruction& i, int size, int spare) {
    if (i.from.kind == Operand::Media) return MEDIA + i.from.reg;
    if (i.from.kind == Operand::Vector) return size == 16 ? whole(i.from.reg) : lowOf(i.from.reg, size);
    const Place at = place(i, size);
    ldrV(logOf(size), spare, at.base, at.offset);
    return spare;
}

// ---- Single numbers ----

void Translator::singles(const Instruction& i) {
    const bool wide = (i.code & PF2) == PF2;
    const int size = wide ? 8 : 4, low = i.code & 0xFF, d = i.to.reg;
    const int b = from(i, size, V0), a = lowOf(d, size), to = newLow(d, size, b);
    switch (low) {
        case 0x51: return v2(alone(wide, 3), to, b);
        case 0x52: case 0x53: {
            // The processor's own guess is rougher than that of x86, so it is improved once.
            const bool isRoot = low == 0x52;
            v2(misc(isRoot, 2, 0x1D), V1, b);
            if (isRoot) v3(times(false), V2, V1, V1);
            v3(isRoot ? same(0, 2, 0x1F) : same(0, 0, 0x1F), V2, b, isRoot ? V2 : V1);
            return v3(single(false, 0), to, V1, V2);
        }
        case 0x58: return v3(single(wide, 2), to, a, b);
        case 0x59: return v3(single(wide, 0), to, a, b);
        case 0x5C: return v3(single(wide, 3), to, a, b);
        case 0x5E: return v3(single(wide, 1), to, a, b);
        default:
            // The second number is the answer whenever the first is not really beyond it.
            v3(greater(wide), V1, low == 0x5D ? b : a, low == 0x5D ? a : b);
            if (to == a && to >= 16) return v3(BIF, to, b, V1);
            v3(BSL, V1, a, b);
            return lowTo(to, V1, size);
    }
}

// Sets the flags as x86 does: less is below, and what cannot be compared is all of it at once.
void Translator::compareSingles(bool wide, int a, int b) {
    if (!wants(ALL_FLAGS)) return;
    compareFloat(wide, a, b);
    if (wants(PF)) cset(PARITY, VC);
    if (wants(AF)) movImm(ADJUST, 0);
    if (wants(CF | ZF | SF | OF)) compareFloatIf(wide, a, b, 4, VC);
    carry = Carry::Subtracted;
    if (!wants(SF)) return;
    readFlags(FLAGS);
    logicImm(false, 0, FLAGS, FLAGS, 0x7FFFFFFF);
    writeFlags(FLAGS);
}

// x86 answers with the smallest number where the result does not fit or there is none.
void Translator::toWhole(Reg to, int from, bool wide, int size) {
    floatToWhole(true, wide, T0, from);
    Label* const back = wayBack();
    Label& odd = atEnd([this, back, from, wide, size] {
        Label zero;
        cbz(true, T0, zero);
        movImm(T0, size == 8 ? 1ull << 63 : size == 4 ? 0xFFFFFFFF80000000 : 0xFFFFFFFFFFFF8000);
        b(*back);
        bind(zero);
        readFlags(T2);
        compareFloat(wide, from, from);
        movImm(T1, size == 8 ? 1ull << 63 : size == 4 ? 0xFFFFFFFF80000000 : 0xFFFFFFFFFFFF8000);
        csel(true, T0, T1, T0, VS);
        writeFlags(T2);
        b(*back);
    });
    cbz(true, T0, odd);
    if (size == 8) {
        logicImm(true, 2, T1, T0, ~(1ull << 63));
        cbz(true, T1, odd);
    } else {
        sbfx(true, T1, T0, 0, 8 * size);
        eor(true, T1, T1, T0);
        cbnz(true, T1, odd);
    }
    bind(*back);
    if (to != T0) mov(size == 8, to, T0);
}

void Translator::toWholes(int to, int from) {
    repeatHigh(V2, 0x4F);  // two to the power of 31
    v3(greater(false), V2, V2, from);
    v2(toWholeWord(false), to, from);
    repeatHigh(V3, 0x80);
    v3(BIF, to, V3, V2);
}

// Two doubles into the lower half, and nothing into the upper one.
void Translator::doublesToWholes(int to, int from) {
    v2(toWholeWord(true), V2, from);
    v3(equal(true), V3, from, from);
    v2(half(shorten(2)), V1, V2);
    lengthen(true, 2, to, V1);
    v3(same(1, 3, 0x11), to, to, V2);
    v3(AND, to, to, V3);
    v2(half(shorten(2)), to, to);
    repeatHigh(V3, 0x80);
    v3(half(BSL), to, V1, V3);
}

// ---- Moving numbers around ----

void Translator::shuffle(int log, int to, int from, int places, int spare) {
    switch (places) {
        case 0xE4: return to == from ? void() : vmov(to, from);
        case 0x4E: return ext(to, from, from, 8);
        case 0x39: return ext(to, from, from, 4);
        case 0x93: return ext(to, from, from, 12);
        case 0x44: return repeatLane(3, to, from, 0);
        case 0xEE: return repeatLane(3, to, from, 1);
        case 0x50: return v3(mix(2, ZIP1), to, from, from);
        case 0xFA: return v3(mix(2, ZIP2), to, from, from);
        case 0xA0: return v3(mix(2, TRN1), to, from, from);
        case 0xF5: return v3(mix(2, TRN2), to, from, from);
        case 0x88: return v3(mix(2, UZP1), to, from, from);
        case 0xDD: return v3(mix(2, UZP2), to, from, from);
        case 0xB1: return v2(misc(0, 2, 0), to, from);
    }
    const int first = places & 3, all = first * 0x55;
    const int target = to == from && places != all ? spare : to;
    repeatLane(log, target, from, first);
    for (int n = 1; n < 4; n++) {
        const int p = places >> 2 * n & 3;
        if (p != first) moveLane(log, target, n, from, p);
    }
    if (target != to) vmov(to, target);
}

// The lower half comes from the register itself and the upper half from the other.
void Translator::shuffleTwo(int to, int from, int places) {
    if (to == from) return shuffle(2, to, from, places, V1);
    switch (places) {
        case 0x44: return v3(mix(3, ZIP1), to, to, from);
        case 0xEE: return v3(mix(3, ZIP2), to, to, from);
        case 0x88: return v3(mix(2, UZP1), to, to, from);
        case 0xDD: return v3(mix(2, UZP2), to, to, from);
        case 0x4E: return ext(to, to, from, 8);
        case 0xE4: return moveLane(3, to, 1, from, 1);
    }
    repeatLane(2, V1, to, places & 3);
    if ((places >> 2 & 3) != (places & 3)) moveLane(2, V1, 1, to, places >> 2 & 3);
    moveLane(2, V1, 2, from, places >> 4 & 3);
    moveLane(2, V1, 3, from, places >> 6 & 3);
    vmov(to, V1);
}

void Translator::vectorCompare(const Instruction& i) {
    const int prefix = i.code & 0x300, d = i.to.reg, size = i.size;
    const bool wide = prefix == P66 || prefix == PF2, alone = size < 16;
    const int b = from(i, size, V0), a = alone ? lowOf(d, size) : whole(d);
    const int kind = int(i.immediate) & 3;
    if (kind == 3) {
        v3(equal(wide), V1, a, a);
        v3(equal(wide), V2, b, b);
        v3(AND, V1, V1, V2);
    } else {
        v3(kind == 0 ? equal(wide) : kind == 1 ? greater(wide) : atLeast(wide), V1, b, a);
    }
    // Kind 3 asks for those that cannot be compared, the opposite of what was found here.
    const bool turned = bool(i.immediate & 4) != (kind == 3);
    if (turned) vnot(V1, V1);
    if (alone) lowTo(newLow(d, size), V1, size);
    else vmov(d, V1);
}

void Translator::vectorShift(const Instruction& i) {
    const int low = i.code & 0xFF;
    const int d = i.to.kind == Operand::Media ? MEDIA + i.to.reg : whole(i.to.reg);
    if (low < 0x80) {
        const int log = low - 0x70, bits = 8 << log;
        int by = int(i.immediate);
        if (low == 0x73 && (i.kind & 3) == 3) {
            if (!by) return;
            if (by >= 16) return vzero(d);
            vzero(V1);
            return i.kind == 3 ? ext(d, d, V1, by) : ext(d, V1, d, 16 - by);
        }
        if (!by) return;
        if (i.kind == 4) return vshr(true, log, d, d, by >= bits ? bits - 1 : by);
        if (by >= bits) return vzero(d);
        return i.kind == 2 ? vshr(false, log, d, d, by) : vshl(log, d, d, by);
    }
    // The count is a number of 64 bits, here cut down to what a lane can take.
    const int log = low & 3;
    const int by = i.from.kind == Operand::Memory ? from(i, i.size, V0) : from(i, 8, V0);
    v2(half(misc(1, 2, 0x14)), V1, by);
    constant(V2, 64, 0);
    v3(same(1, 2, 0x0D), V1, V1, V2);
    repeatLane(log, V1, V1, 0);
    if (low < 0xF0) v2(misc(1, log, 0x0B), V1, V1);
    v3(same(low < 0xE0 || low >= 0xF0, log, 8), d, d, V1);
}

// Zero tells that nothing of the first is set, and the carry that nothing of the second is.
void Translator::testFlags(int same, int other) {
    fromVector64(T0, same);
    laneTo(3, T1, same, 1);
    orr(true, T0, T0, T1);
    fromVector64(T1, other);
    laneTo(3, T2, other, 1);
    orr(true, T1, T1, T2);
    cmp(true, T0, ZR);
    cset(T2, EQ);
    cmp(true, T1, ZR);
    cset(T3, NE);
    lsl(false, T2, T2, 30);
    orr(false, T2, T2, T3, LSL, 29);
    writeFlags(T2);
    carry = Carry::Subtracted;
    if (wants(PF)) movImm(PARITY, 1);
    if (wants(AF)) movImm(ADJUST, 0);
}

void Translator::vectorHelp(const Instruction& i) {
    const int s = from(i, 16, V0);
    settleAll();
    if (!(i.code & 1)) used[0] = 16;  // some of these answer there
    strQ(s, STATE, FIELD(operand));
    help(helpVector, uint32_t(i.code) << 16 | uint32_t(i.immediate & 0xFF) << 8 | uint32_t(i.size == 8) << 4 | uint32_t(i.to.reg));
}

// ---- All of them ----

void Translator::vector(const Instruction& i) {
    const int code = i.code, prefix = code & 0x300, low = code & 0xFF, size = i.size, places = int(i.immediate) & 0xFF;
    const bool media = i.to.kind == Operand::Media || i.from.kind == Operand::Media || low == 0x77;
    const bool inMemory = i.to.kind == Operand::Memory;
    const int table = code & (M38 | M3A), plain = table | low;
    Place at{};
    if (media) {
        // These registers are the x87 ones by another name, counted from the bottom.
        top = 0;
        wholes = 0;
    }
    const auto keep = [&] { return i.to.kind == Operand::Media ? MEDIA + i.to.reg : whole(i.to.reg); };
    const auto fresh = [&] {
        if (i.to.kind == Operand::Media) return MEDIA + i.to.reg;
        forgetLow(i.to.reg);
        return int(i.to.reg);
    };
    // The place of the x86 instruction's register when it stores.
    const auto stored = [&](int bytes) { return from(i, bytes, V0); };
    const auto store = [&](int log, int value) {
        at = place(i, 1 << log);
        strV(log, value, at.base, at.offset);
    };

    if (table == 0 && low == 0xAE) {
        at = place(i, 4);
        if (i.kind == 0 || i.kind == 4 || i.kind == 6) {
            settleAll();
            const Reg where = wholePlace(at);
            str(3, where, STATE, FIELD(argument));
            storeTop();
            return help(helpFloat, i.kind ? SAVE_PARTS : SAVE_ALL);
        }
        if (i.kind == 3) {
            ldr(2, T0, STATE, FIELD(vectorControl));
            return str(2, T0, at.base, at.offset);
        }
        ldr(2, T0, at.base, at.offset);
        str(2, T0, STATE, FIELD(vectorControl));
        // The same two bits choose the rounding, but the other way round.
        ubfx(false, T1, T0, 14, 1);
        ubfx(false, T2, T0, 13, 1);
        bfi(false, T1, T2, 1, 1);
        lsl(false, T1, T1, 22);
        ubfx(false, T2, T0, 15, 1);
        orr(false, T2, T2, T0, LSR, 6);
        logicImm(false, 0, T2, T2, 1);
        orr(false, T1, T1, T2, LSL, 24);
        str(3, T1, STATE, FIELD(rounding));
        return writeRounding(T1);
    }

    // Single fractions, except for those that work on whole registers.
    if (table == 0 && prefix >= PF3 && ((low >= 0x51 && low <= 0x59) || (low >= 0x5C && low <= 0x5F))) return singles(i);

    // With fractions the prefix chooses their size, and otherwise it only tells MMX from SSE.
    const bool logic = low == 0x54 || low == 0x56 || low == 0x57;
    const bool fractions = !table && !logic && (low == 0x14 || low == 0x15 || (low >= 0x50 && low < 0x60) || low == 0x7C);
    if (uint32_t word = oneForOne(fractions ? code : plain)) {
        if (word == EOR && i.from.kind == i.to.kind && i.from.reg == i.to.reg) {
            left = 4;
            return vzero(fresh());
        }
        const int mine = usedOf(i.to), other = usedOf(i.from);
        if (word == AND) left = uint8_t(mine < other ? mine : other);
        if (word == ORR || word == EOR) left = uint8_t(mine > other ? mine : other);
        // Of two that are alone the lower one of each comes first.
        if (word == mix(2, ZIP1) && mine == 4 && other == 4) left = 8;
        // Of 8 bytes, the pairs and the upper halves lie elsewhere than of 16.
        if (media && (table || (low >= 0x68 && low <= 0x6A))) word = half(word);
        const int b = from(i, size, V0), d = keep();
        return v3(word, d, d, b);
    }

    switch (code) {
        // Loads, stores and moves.
        case 0x10: case 0x10 | P66: case 0x28: case 0x28 | P66: case 0x6F: case 0x6F | P66: case 0x6F | PF3: case 0xF0 | PF2:
        case M38 | P66 | 0x2A: {
            if (i.from.kind == Operand::Memory) {
                at = place(i, size);
                return ldrV(logOf(size), fresh(), at.base, at.offset);
            }
            left = uint8_t(usedOf(i.from));
            const int s = from(i, size, V0), d = fresh();
            return s == d ? void() : vmov(d, s);
        }
        case 0x11: case 0x11 | P66: case 0x29: case 0x29 | P66: case 0x2B: case 0x2B | P66: case 0x7F: case 0x7F | P66: case 0x7F | PF3:
        case 0xE7: case 0xE7 | P66: {
            const int s = stored(size);
            if (inMemory) return store(logOf(size), s);
            left = uint8_t(usedOf(i.from));
            const int d = fresh();
            return s == d ? void() : vmov(d, s);
        }
        case 0x10 | PF3: case 0x10 | PF2: {
            if (i.from.kind == Operand::Memory) {
                at = place(i, size);
                left = uint8_t(size);
                return ldrV(logOf(size), fresh(), at.base, at.offset);
            }
            const int s = from(i, size, V0);
            return lowTo(newLow(i.to.reg, size, s), s, size);
        }
        case 0x11 | PF3: case 0x11 | PF2: {
            const int s = stored(size);
            if (inMemory) return store(logOf(size), s);
            return lowTo(newLow(i.to.reg, size, s), s, size);
        }
        case 0x12: case 0x12 | P66:
            if (i.from.kind == Operand::Memory) {
                at = place(i, 8);
                return ldrV(3, newLow(i.to.reg, 8), at.base, at.offset);
            } else {
                const int s = whole(i.from.reg);
                return moveLane(3, keep(), 0, s, 1);
            }
        case 0x13: case 0x13 | P66: return store(3, stored(8));
        case 0x16: case 0x16 | P66: {
            const int s = from(i, 8, V0);
            return moveLane(3, keep(), 1, s, 0);
        }
        case 0x17: case 0x17 | P66:
            repeatLane(3, V1, whole(i.from.reg), 1);
            return store(3, V1);
        case 0x12 | PF2: {
            const int s = from(i, 8, V0);
            return repeatLane(3, fresh(), s, 0);
        }
        case 0x12 | PF3: case 0x16 | PF3: {
            const int s = from(i, 16, V0);
            return v3(mix(2, low == 0x12 ? TRN1 : TRN2), fresh(), s, s);
        }
        case 0x6E: case 0x6E | P66:
            left = uint8_t(size);
            if (i.from.kind == Operand::Memory) {
                at = place(i, size);
                return ldrV(logOf(size), fresh(), at.base, at.offset);
            }
            return size == 8 ? toVector(fresh(), HOST[i.from.reg]) : toVector32(fresh(), HOST[i.from.reg]);
        case 0x7E: case 0x7E | P66: {
            const int s = stored(size);
            if (inMemory) return store(logOf(size), s);
            return size == 8 ? fromVector64(HOST[i.to.reg], s) : fromVector(HOST[i.to.reg], s);
        }
        case 0x7E | PF3: case 0xD6 | PF3: case 0xD6 | PF2: {
            left = 8;
            if (i.from.kind == Operand::Memory) {
                at = place(i, 8);
                return ldrV(3, fresh(), at.base, at.offset);
            }
            const int s = from(i, 8, V0), d = fresh();
            return v2(alone(true, 0), d, s);
        }
        case 0xD6 | P66: {
            left = 8;
            const int s = stored(8);
            return inMemory ? store(3, s) : v2(alone(true, 0), fresh(), s);
        }
        case 0xF7: case 0xF7 | P66: {
            const int mask = from(i, size, V0), d = keep(), log = logOf(size);
            v2(misc(0, 0, 0x0A), V1, mask);
            ldrV(log, V2, DESTINATION);
            v3(BIT, V2, d, V1);
            return strV(log, V2, DESTINATION);
        }

        // Logic that takes the opposite of the first operand.
        case 0x55: case 0x55 | P66: case 0xDF: case 0xDF | P66: {
            left = uint8_t(usedOf(i.from));
            const int b = from(i, size, V0), d = keep();
            return v3(BIC, d, b, d);
        }

        // Arithmetic on fractions.
        case 0x51: case 0x51 | P66: {
            const int b = from(i, 16, V0);
            return v2(root(prefix), fresh(), b);
        }
        case 0x52: case 0x53: {
            const int b = from(i, 16, V0);
            const bool isRoot = low == 0x52;
            v2(misc(isRoot, 2, 0x1D), V1, b);
            if (isRoot) v3(times(false), V2, V1, V1);
            v3(isRoot ? same(0, 2, 0x1F) : same(0, 0, 0x1F), V2, b, isRoot ? V2 : V1);
            return v3(times(false), fresh(), V1, V2);
        }
        case 0x5D: case 0x5D | P66: case 0x5F: case 0x5F | P66: {
            const int b = from(i, 16, V0), d = keep();
            v3(greater(prefix), V1, low == 0x5D ? b : d, low == 0x5D ? d : b);
            return v3(BIF, d, b, V1);
        }
        case 0x7D | P66: case 0x7D | PF2: {
            const bool wide = prefix == P66;
            const int b = from(i, 16, V0), d = keep();
            v3(mix(wide ? 3 : 2, UZP1), V1, d, b);
            v3(mix(wide ? 3 : 2, UZP2), V2, d, b);
            return v3(minus(wide), d, V1, V2);
        }
        case 0xD0 | P66: case 0xD0 | PF2: {
            const bool wide = prefix == P66;
            const int b = from(i, 16, V0), d = keep(), log = wide ? 3 : 2;
            v3(minus(wide), V1, d, b);
            v3(plus(wide), d, d, b);
            moveLane(log, d, 0, V1, 0);
            return wide ? void() : moveLane(log, d, 2, V1, 2);
        }
        case 0xC2: case 0xC2 | P66: case 0xC2 | PF3: case 0xC2 | PF2: return vectorCompare(i);
        case 0x2E: case 0x2E | P66: case 0x2F: case 0x2F | P66: {
            left = used[i.to.reg];
            const int b = from(i, size, V0);
            return compareSingles(prefix, lowOf(i.to.reg, size), b);
        }
        case M3A | P66 | 0x08: case M3A | P66 | 0x09: {
            const bool wide = low & 1;
            const int b = from(i, 16, V0);
            const uint32_t words[4] = {misc(0, wide, 0x18), misc(0, wide, 0x19), misc(0, 2 | wide, 0x18), misc(0, 2 | wide, 0x19)};
            return v2(places & 4 ? asSet(wide) : words[places & 3], fresh(), b);
        }
        case M3A | P66 | 0x0A: case M3A | P66 | 0x0B: {
            static const uint32_t words[4] = {8, 10, 9, 11};
            const int b = from(i, size, V0);
            return v2(alone(low & 1, places & 4 ? 15 : words[places & 3]), newLow(i.to.reg, size, b), b);
        }
        case M3A | P66 | 0x40: case M3A | P66 | 0x41: {
            const bool wide = low & 1;
            const int b = from(i, 16, V0), d = keep(), log = wide ? 3 : 2, lanes = wide ? 2 : 4;
            v3(times(wide), V1, d, b);
            for (int n = 0; n < lanes; n++) if (!(places >> (4 + n) & 1)) laneFrom(log, V1, n, ZR);
            v3(pairs(wide), V1, V1, V1);
            if (!wide) v3(pairs(false), V1, V1, V1);
            repeatLane(log, d, V1, 0);
            for (int n = 0; n < lanes; n++) if (!(places >> n & 1)) laneFrom(log, d, n, ZR);
            return;
        }

        // From one kind of number to another.
        case 0x2A: {
            const int s = from(i, 8, V0);
            return v2(half(fromWhole(false)), newLow(i.to.reg, 8, s), s);
        }
        case 0x2A | P66: {
            const int s = from(i, 8, V0), d = fresh();
            lengthen(true, 2, d, s);
            return v2(fromWhole(true), d, d);
        }
        case 0x2A | PF3: case 0x2A | PF2: {
            const bool wide = prefix == PF2;
            const Reg value = get(i, i.from, size, T0, at);
            return wholeToFloat(size == 8, wide, newLow(i.to.reg, wide ? 8 : 4), value);
        }
        case 0x2C | PF3: case 0x2C | PF2: case 0x2D | PF3: case 0x2D | PF2: {
            const bool wide = prefix == PF2;
            int s = from(i, i.fromSize, V0);
            if (low == 0x2D) {
                v2(alone(wide, 15), V0, s);
                s = V0;
            }
            return toWhole(HOST[i.to.reg], s, wide, size);
        }
        case 0x2C: case 0x2D: case 0x2C | P66: case 0x2D | P66: {
            int s = from(i, i.fromSize, V0);
            if (low == 0x2D) {
                v2(asSet(prefix), V0, s);
                s = V0;
            }
            return prefix ? doublesToWholes(MEDIA + i.to.reg, s) : toWholes(MEDIA + i.to.reg, s);
        }
        case 0x5A: {
            // Compilers turn a single number into a double this way.
            left = usedOf(i.from) == 4 ? 8 : 16;
            const int s = from(i, 8, V0);
            return v2(half(misc(0, 1, 0x17)), fresh(), s);
        }
        case 0x5A | P66: {
            left = usedOf(i.from) <= 8 ? 4 : 8;
            const int s = from(i, 16, V0);
            return v2(half(misc(0, 1, 0x16)), fresh(), s);
        }
        case 0x5A | PF3: {
            const int s = from(i, 4, V0);
            return toDouble(newLow(i.to.reg, 8, s), s);
        }
        case 0x5A | PF2: {
            const int s = from(i, 8, V0);
            return toSingle(newLow(i.to.reg, 4, s), s);
        }
        case 0x5B: {
            const int s = from(i, 16, V0);
            return v2(fromWhole(false), fresh(), s);
        }
        case 0x5B | P66: case 0x5B | PF3: {
            int s = from(i, 16, V0);
            if (prefix == P66) {
                v2(asSet(false), V0, s);
                s = V0;
            }
            return toWholes(fresh(), s);
        }
        case 0xE6 | PF3: {
            const int s = from(i, 8, V0), d = fresh();
            lengthen(true, 2, d, s);
            return v2(fromWhole(true), d, d);
        }
        case 0xE6 | P66: case 0xE6 | PF2: {
            int s = from(i, 16, V0);
            if (prefix == PF2) {
                v2(asSet(true), V0, s);
                s = V0;
            }
            return doublesToWholes(fresh(), s);
        }

        // Moving numbers around.
        case 0x70: case 0x70 | PF2: case 0x70 | PF3: {
            const int s = from(i, size, V0), d = fresh(), base = prefix == PF3 ? 4 : 0;
            vmov(V1, s);
            if (s != d) vmov(d, s);
            for (int n = 0; n < 4; n++) {
                const int p = places >> 2 * n & 3;
                if (p != n) moveLane(1, d, base + n, V1, base + p);
            }
            return;
        }
        case 0x70 | P66: {
            const int s = from(i, 16, V0);
            return shuffle(2, fresh(), s, places, V1);
        }
        case 0xC6: {
            const int s = from(i, 16, V0);
            return shuffleTwo(keep(), s, places);
        }
        case 0xC6 | P66: {
            const int s = from(i, 16, V0), d = keep();
            switch (places & 3) {
                case 0: return v3(mix(3, ZIP1), d, d, s);
                case 1: return ext(d, d, s, 8);
                case 2: return s == d ? void() : moveLane(3, d, 1, s, 1);
                default: return v3(mix(3, ZIP2), d, d, s);
            }
        }
        case M38 | 0x00: case M38 | P66: {
            const int s = from(i, size, V0), d = keep();
            repeatByte(V1, media ? 0x87 : 0x8F);
            v3(AND, V1, V1, s);
            return lookUp(d, d, V1);
        }
        case M3A | 0x0F: case M3A | P66 | 0x0F: {
            const int s = from(i, size, V0), d = keep();
            int by = places;
            if (media) {
                v3(mix(3, ZIP1), d, s, d);
                if (by >= 16) return vzero(d);
                vzero(V1);
                return by ? ext(d, d, V1, by) : void();
            }
            if (by >= 32) return vzero(d);
            if (by < 16) return by ? ext(d, s, d, by) : s == d ? void() : vmov(d, s);
            if (by == 16) return;
            vzero(V1);
            return ext(d, d, V1, by - 16);
        }
        case M38 | P66 | 0x10: case M38 | P66 | 0x14: case M38 | P66 | 0x15: {
            const int log = low == 0x10 ? 0 : low == 0x14 ? 2 : 3;
            const int s = from(i, 16, V0);
            v2(misc(0, log, 0x0A), V1, whole(0));
            return v3(BIT, keep(), s, V1);
        }
        case M3A | P66 | 0x0C: case M3A | P66 | 0x0D: case M3A | P66 | 0x0E: {
            const int log = low == 0x0C ? 2 : low == 0x0D ? 3 : 1, s = from(i, 16, V0), d = keep();
            for (int n = 0; n < 16 >> log; n++) if (places >> n & 1) moveLane(log, d, n, s, n);
            return;
        }
        case M3A | P66 | 0x21: {
            const bool memory = i.from.kind == Operand::Memory;
            const int s = memory ? from(i, 4, V0) : whole(i.from.reg), d = keep();
            moveLane(2, d, places >> 4 & 3, s, memory ? 0 : places >> 6);
            for (int n = 0; n < 4; n++) if (places >> n & 1) laneFrom(2, d, n, ZR);
            return;
        }
        case M3A | P66 | 0x14: case M3A | P66 | 0x15: case M3A | P66 | 0x16: case M3A | P66 | 0x17: {
            const int log = logOf(size), n = places & ((16 >> log) - 1), s = whole(i.from.reg);
            if (!inMemory) return laneTo(log, HOST[i.to.reg], s, n);
            repeatLane(log, V1, s, n);
            return store(log, V1);
        }
        case 0xC4: case 0xC4 | P66: case M3A | P66 | 0x20: case M3A | P66 | 0x22: {
            const int log = logOf(size), n = places & (((media ? 8 : 16) >> log) - 1), d = keep();
            if (i.from.kind != Operand::Memory) return laneFrom(log, d, n, HOST[i.from.reg]);
            at = place(i, size);
            ldrV(log, V0, at.base, at.offset);
            return moveLane(log, d, n, V0, 0);
        }
        case 0xC5: case 0xC5 | P66: {
            const int s = media ? MEDIA + i.from.reg : whole(i.from.reg);
            return laneTo(1, HOST[i.to.reg], s, places & (media ? 3 : 7));
        }
        case 0xD7: case 0xD7 | P66: {
            const int s = media ? MEDIA + i.from.reg : whole(i.from.reg);
            const Reg to = HOST[i.to.reg];
            vshr(false, 0, V1, s, 7);
            vshrAdd(1, V1, V1, 7);
            vshrAdd(2, V1, V1, 14);
            vshrAdd(3, V1, V1, 28);
            laneTo(0, to, V1, 0);
            if (media) return;
            laneTo(0, T1, V1, 8);
            return orr(false, to, to, T1, LSL, 8);
        }
        case 0x50: case 0x50 | P66: {
            const int s = whole(i.from.reg);
            const Reg to = HOST[i.to.reg];
            vshr(false, prefix ? 3 : 2, V1, s, prefix ? 63 : 31);
            if (!prefix) vshrAdd(3, V1, V1, 31);
            laneTo(0, to, V1, 0);
            laneTo(0, T1, V1, 8);
            return orr(false, to, to, T1, LSL, prefix ? 1 : 2);
        }

        // Whole numbers.
        case 0x63: case 0x63 | P66: case 0x67: case 0x67 | P66: case 0x6B: case 0x6B | P66: case M38 | P66 | 0x2B: {
            const uint32_t word = plain == 0x63 ? shortenSigned(0) : plain == 0x67 ? shortenToUnsigned(0) : plain == 0x6B ? shortenSigned(1) : shortenToUnsigned(1);
            const int s = from(i, size, V0), d = keep();
            if (media) {
                v3(mix(3, ZIP1), V1, d, s);
                return v2(half(word), d, V1);
            }
            v2(half(word), V1, d);
            v2(word, V1, s);
            return vmov(d, V1);
        }
        case 0xF5: case 0xF5 | P66: case 0xE4: case 0xE4 | P66: case 0xE5: case 0xE5 | P66: case M38 | 0x0B: case M38 | P66 | 0x0B: {
            const int s = from(i, size, V0), d = keep(), other = plain == 0xE4;
            v3(longer(other, 1, 0xC), V1, d, s);
            v3(longer(other, 1, 0xC) | FULL, V2, d, s);
            if (plain == 0xF5) return v3(same(0, 2, 0x17), d, V1, V2);
            if (!table) return v3(mix(1, UZP2), d, V1, V2);
            roundNarrow(false, 1, V3, V1, 15);
            roundNarrow(true, 1, V3, V2, 15);
            return vmov(d, V3);
        }
        case 0xF4: case 0xF4 | P66: case M38 | P66 | 0x28: {
            const int s = from(i, size, V0), d = keep();
            v3(mix(2, UZP1), V1, d, d);
            v3(mix(2, UZP1), V2, s, s);
            return v3(longer(!table, 2, 0xC), d, V1, V2);
        }
        case 0xF6: case 0xF6 | P66: {
            const int s = from(i, size, V0), d = keep();
            v3(same(1, 0, 0x0E), d, d, s);
            for (int log = 0; log < 3; log++) v2(misc(1, log, 2), d, d);
            return;
        }
        case M38 | 0x03: case M38 | P66 | 0x03: case M38 | 0x05: case M38 | P66 | 0x05: case M38 | 0x06: case M38 | P66 | 0x06:
        case M38 | 0x07: case M38 | P66 | 0x07: {
            const int s = from(i, size, V0), d = keep(), log = low == 6 ? 2 : 1;
            v3(media ? half(mix(log, UZP1)) : mix(log, UZP1), V1, d, s);
            v3(media ? half(mix(log, UZP2)) : mix(log, UZP2), V2, d, s);
            return v3(low == 3 ? same(0, 1, 1) : low == 7 ? same(0, 1, 5) : same(1, log, 0x10), d, V1, V2);
        }
        case M38 | 0x04: case M38 | P66 | 0x04: {
            const int s = from(i, size, V0), d = keep();
            lengthen(false, 0, V1, d);
            lengthen(true, 0, V2, s);
            v3(same(0, 1, 0x13), V1, V1, V2);
            lengthen(false, 0, V2, d, true);
            lengthen(true, 0, V3, s, true);
            v3(same(0, 1, 0x13), V2, V2, V3);
            v3(mix(1, UZP1), V3, V1, V2);
            v3(mix(1, UZP2), V1, V1, V2);
            return v3(same(0, 1, 1), d, V3, V1);
        }
        case M38 | 0x08: case M38 | P66 | 0x08: case M38 | 0x09: case M38 | P66 | 0x09: case M38 | 0x0A: case M38 | P66 | 0x0A: {
            const int s = from(i, size, V0), d = keep(), log = low - 8;
            v2(misc(0, log, 0x0A), V1, s);
            v2(misc(0, log, 9), V2, s);
            v3(EOR, d, d, V1);
            v3(same(1, log, 0x10), d, d, V1);
            return v3(BIC, d, d, V2);
        }
        case M38 | 0x1C: case M38 | P66 | 0x1C: case M38 | 0x1D: case M38 | P66 | 0x1D: case M38 | 0x1E: case M38 | P66 | 0x1E: {
            const int s = from(i, size, V0);
            return v2(misc(0, low - 0x1C, 0x0B), fresh(), s);
        }
        case M38 | P66 | 0x20: case M38 | P66 | 0x21: case M38 | P66 | 0x22: case M38 | P66 | 0x23: case M38 | P66 | 0x24:
        case M38 | P66 | 0x25: case M38 | P66 | 0x30: case M38 | P66 | 0x31: case M38 | P66 | 0x32: case M38 | P66 | 0x33:
        case M38 | P66 | 0x34: case M38 | P66 | 0x35: {
            static const uint8_t first[6] = {0, 0, 0, 1, 1, 2}, steps[6] = {1, 2, 3, 1, 2, 1};
            int s = from(i, size, V0);
            const int d = fresh(), which = low & 7;
            for (int n = 0; n < steps[which]; n++) {
                lengthen(low < 0x30, first[which] + n, d, s);
                s = d;
            }
            return;
        }
        case M38 | P66 | 0x17: {
            const int s = from(i, 16, V0), d = keep();
            v3(AND, V1, d, s);
            v3(BIC, V2, s, d);
            return testFlags(V1, V2);
        }
        case M38 | P66 | 0xDB: {
            if (!options.extras.aes) break;
            const int s = from(i, 16, V0);
            return v2(AES_UNMIX, fresh(), s);
        }
        case M38 | P66 | 0xDC: case M38 | P66 | 0xDD: case M38 | P66 | 0xDE: case M38 | P66 | 0xDF: {
            // The key comes before a round here and after it there.
            if (!options.extras.aes) break;
            int s = from(i, 16, V0);
            const int d = keep();
            if (s == d) vmov(V0, s), s = V0;
            const bool forth = low < 0xDE;
            vzero(V1);
            v2(forth ? AES_FORTH : AES_BACK, d, V1);
            if (!(low & 1)) v2(forth ? AES_MIX : AES_UNMIX, d, d);
            return v3(EOR, d, d, s);
        }
        case M3A | P66 | 0xDF: {
            // Two of the four words with their bytes replaced, each also turned round by one byte. The
            // round moves the bytes about, so they are taken from where they are then.
            if (!options.extras.aes) break;
            const int s = from(i, 16, V0), d = fresh();
            vmov(V1, s);
            vzero(V2);
            v2(AES_FORTH, V1, V2);
            movImm(T0, 0x040B0E010B0E0104);
            movImm(T1, 0x0C0306090306090C);
            toVector(V2, T0);
            laneFrom(3, V2, 1, T1);
            lookUp(d, V1, V2);
            if (!places) return;
            movImm(T0, uint64_t(places) << 32);
            fill(3, V1, T0);
            return v3(EOR, d, d, V1);
        }
        case M3A | P66 | 0x44: {
            if (!options.extras.multiply) break;
            const int s = from(i, 16, V0), d = keep();
            if (places & 1) repeatLane(3, V1, d, 1);
            if (places & 16) repeatLane(3, V2, s, 1);
            return v3(MULTIPLY_BITS, d, places & 1 ? V1 : d, places & 16 ? V2 : s);
        }
        case M38 | P66 | 0x41: case M3A | P66 | 0x42: case M3A | P66 | 0x60: case M3A | P66 | 0x61: case M3A | P66 | 0x62:
        case M3A | P66 | 0x63: return vectorHelp(i);
        case 0x77: return;
    }
    const int column = low & 15;
    if (!table && ((low >= 0x71 && low <= 0x73) || (low >= 0xD0 && column >= 1 && column <= 3))) return vectorShift(i);
    leave(Stop::Unknown, i.pc);
}

}  // namespace cpu
