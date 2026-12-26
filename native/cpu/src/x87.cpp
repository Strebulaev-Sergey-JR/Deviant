// The x87 unit, with doubles in place of its numbers of 80 bits. Which place is the top of its
// stack is known while translating, so its numbers live in registers like all others.
#include "registers.h"
#include "translator.h"

namespace cpu {

void Translator::storeTop() {
    if (top) movImm(BRIEF, uint64_t(top));
    str(2, top ? BRIEF : ZR, STATE, FIELD(top));
}

void Translator::arithmetic87(int op, int to, int a, int b) {
    switch (op) {
        case 0: return v3(single(true, 2), to, a, b);
        case 1: return v3(single(true, 0), to, a, b);
        case 4: return v3(single(true, 3), to, a, b);
        case 5: return v3(single(true, 3), to, b, a);
        case 6: return v3(single(true, 1), to, a, b);
        default: return v3(single(true, 1), to, b, a);
    }
}

// The answer goes to the unit's own status, and leaves the flags of the processor alone.
void Translator::compare87(int a, int b) {
    const bool keeps = wants(CF | ZF | SF | OF);
    if (keeps) readFlags(T4);
    compareFloat(true, a, b);
    cset(T0, LT);
    cset(T1, VS);
    cset(T2, EQ);
    orr(false, T2, T2, T1);
    orr(false, T0, T0, T1, LSL, 2);
    orr(false, T0, T0, T2, LSL, 6);
    lsl(false, T0, T0, 8);
    str(2, T0, STATE, FIELD(status));
    if (keeps) writeFlags(T4);
}

// Rounds the top into V0 as the unit's control word says: mostly to the nearest.
void Translator::round87() {
    const int v = number(0);
    ldr(2, T3, STATE, FIELD(control));
    ubfx(false, T3, T3, 10, 2);
    Label* const back = wayBack();
    Label& other = atEnd([this, v, back] {
        Label up, cut;
        tbz(T3, 0, up);
        tbnz(T3, 1, cut);
        v2(alone(true, 10), V0, v);
        b(*back);
        bind(up);
        v2(alone(true, 9), V0, v);
        b(*back);
        bind(cut);
        v2(alone(true, 11), V0, v);
        b(*back);
    });
    cbnz(false, T3, other);
    v2(alone(true, 8), V0, v);
    bind(*back);
}

void Translator::storeWhole87(const Instruction& i, int size, bool cut) {
    if (size == 8 && wholes >> place87(0) & 1) {
        const Place at = place(i, 8);
        return strV(3, WHOLE + place87(0), at.base, at.offset);
    }
    if (!cut) round87();
    toWhole(T0, cut ? number(0) : V0, true, size);
    const Place at = place(i, size);
    str(logOf(size), T0, at.base, at.offset);
}

void Translator::help87(uint32_t what) {
    settleAll();
    storeTop();
    help(helpFloat, what);
    wholes = 0;
}

void Translator::floating(const Instruction& i) {
    const int group = i.code >> 8, row = i.code >> 3 & 7, n = i.code & 7, low = i.code & 0xFF;
    const auto load = [&](int size, int to) {
        const Place at = place(i, size);
        ldrV(logOf(size), to, at.base, at.offset);
    };
    const auto save = [&](int size, int value) {
        const Place at = place(i, size);
        strV(logOf(size), value, at.base, at.offset);
        if (!i.address.relative) stored87 = {i.next(), i.address, size, value};
    };
    const auto isBack = [&](int size) { return stored87.next == i.pc && stored87.size == size && stored87.address == i.address; };
    const auto withAddress = [&](uint32_t what) {
        const Reg where = wholePlace(i);
        str(3, where, STATE, FIELD(argument));
        help87(what);
    };
    // A whole number of 2 or 4 bytes from memory as a double.
    const auto loadWhole = [&](int size, int to) {
        const Place at = place(i, size);
        ldrs(false, logOf(size), T0, at.base, at.offset);
        wholeToFloat(false, true, to, T0);
    };

    if (low < 0xC0) {
        if (!(group & 1)) {
            if (group == 0 || group == 4) {
                load(group ? 8 : 4, V0);
                if (!group) toDouble(V0, V0);
            } else {
                loadWhole(group == 2 ? 4 : 2, V0);
            }
            if (row == 2 || row == 3) {
                compare87(number(0), V0);
                return row == 3 ? pop87() : void();
            }
            arithmetic87(row, number(0), number(0), V0);
            return changed(0);
        }
        switch (group << 4 | row) {
            case 0x10:
                push87();
                if (isBack(4)) return toDouble(number(0), stored87.value);
                load(4, number(0));
                return toDouble(number(0), number(0));
            case 0x12: case 0x13:
                toSingle(V0, number(0));
                save(4, V0);
                return row == 3 ? pop87() : void();
            case 0x15: {
                const Place at = place(i, 2);
                ldr(1, T0, at.base, at.offset);
                return str(2, T0, STATE, FIELD(control));
            }
            case 0x16: return withAddress(SAVE_ENVIRONMENT);
            case 0x17: {
                const Place at = place(i, 2);
                ldr(2, T0, STATE, FIELD(control));
                return str(1, T0, at.base, at.offset);
            }
            case 0x30: push87(); return loadWhole(4, number(0));
            case 0x31: storeWhole87(i, 4, true); return pop87();
            case 0x32: return storeWhole87(i, 4, false);
            case 0x33: storeWhole87(i, 4, false); return pop87();
            case 0x35: {
                // Ordinary numbers are made here: their digits, times a power of two with the sign.
                const Reg where = wholePlace(i);
                settleAll();
                carryAsAfter(Carry::Subtracted);
                wholes = 0;
                Label* const back = wayBack();
                const int to = 16 + ((top - 1) & 7);
                Label& odd = atEnd([this, where, back, to] {
                    Label other;
                    ubfx(false, T2, T1, 0, 15);
                    orr(true, T2, T2, T0);
                    cbnz(true, T2, other);
                    // Zero, with its sign.
                    lsl(true, T1, T1, 48);
                    toVector(to, T1);
                    b(*back);
                    bind(other);
                    str(3, where, STATE, FIELD(argument));
                    storeTop();
                    help(helpFloat, LOAD_EXTENDED);
                    b(*back);
                });
                ldr(3, T0, where);
                ldr(1, T1, where, 8);
                ubfx(false, T2, T1, 0, 15);
                constantAdd(false, true, false, T2, T2, 16383 - 512, BRIEF);
                lsr(false, T3, T2, 10);
                cbnz(false, T3, odd);
                ifBit(false, T0, 63, odd);
                push87();
                wholeToFloatUnsigned(V0, T0);
                constantAdd(false, false, false, T2, T2, 1023 - 512 - 63, BRIEF);
                lsr(false, T1, T1, 15);
                bfi(false, T2, T1, 11, 1);
                lsl(true, T2, T2, 52);
                toVector(V1, T2);
                v3(single(true, 0), number(0), V0, V1);
                return bind(*back);
            }
            case 0x37: {
                const Reg where = wholePlace(i);
                settleAll();
                carryAsAfter(Carry::Subtracted);
                wholes = 0;
                Label* const back = wayBack();
                Label& odd = atEnd([this, where, back] {
                    Label other;
                    lsl(true, T2, T0, 1);
                    cbnz(true, T2, other);
                    lsr(true, T1, T0, 48);
                    str(3, ZR, where);
                    str(1, T1, where, 8);
                    b(*back);
                    bind(other);
                    str(3, where, STATE, FIELD(argument));
                    storeTop();
                    help(helpFloat, SAVE_EXTENDED);
                    b(*back);
                });
                // Zero goes a way of its own. What is no number or too small for all digits is for the helper.
                fromVector64(T0, number(0));
                ubfx(true, T1, T0, 52, 11);
                addSubImm(false, false, false, T2, T1, 1);
                ubfx(false, T2, T2, 1, 10);
                cbz(false, T2, odd);
                lsl(true, T2, T0, 11);
                logicImm(true, 1, T2, T2, 1ull << 63);
                constantAdd(false, false, false, T1, T1, 16383 - 1023, BRIEF);
                lsr(true, T0, T0, 63);
                bfi(false, T1, T0, 15, 1);
                str(3, T2, where);
                str(1, T1, where, 8);
                bind(*back);
                return pop87();
            }
            case 0x50:
                push87();
                if (!isBack(8)) return load(8, number(0));
                return stored87.value == number(0) ? void() : vmov(number(0), stored87.value);
            case 0x51: storeWhole87(i, 8, true); return pop87();
            case 0x52: return save(8, number(0));
            case 0x53: save(8, number(0)); return pop87();
            case 0x56: withAddress(SAVE_FLOAT); top = 0; return;
            case 0x57: {
                const Place at = place(i, 2);
                ldr(2, T0, STATE, FIELD(status));
                movImm(T1, uint64_t(top) << 11);
                orr(false, T0, T0, T1);
                return str(1, T0, at.base, at.offset);
            }
            case 0x70: push87(); return loadWhole(2, number(0));
            case 0x71: storeWhole87(i, 2, true); return pop87();
            case 0x72: return storeWhole87(i, 2, false);
            case 0x73: storeWhole87(i, 2, false); return pop87();
            case 0x74: withAddress(LOAD_DECIMAL); return push87();
            case 0x75: {
                push87();
                const int kept = options.wide ? V0 : WHOLE + place87(0);
                load(8, kept);
                put(0x5E61D800u | uint32_t(kept) << 5 | uint32_t(number(0)));
                if (!options.wide) wholes |= uint8_t(1 << place87(0));
                return;
            }
            case 0x76: withAddress(SAVE_DECIMAL); return pop87();
            case 0x77: storeWhole87(i, 8, false); return pop87();
        }
        return leave(Stop::Unknown, i.pc);
    }

    const auto constant = [&](uint64_t bits) {
        push87();
        movImm(T0, bits);
        toVector(number(0), bits ? T0 : ZR);
    };
    switch (group) {
        case 0: case 4: case 6: {
            if (row == 2 || row == 3) {
                compare87(number(0), number(n));
                if (row == 3) pop87();
                if (group == 6) pop87();
                return;
            }
            const int to = group ? n : 0;
            arithmetic87(row, number(to), number(0), number(n));
            changed(to);
            return group == 6 ? pop87() : void();
        }
        case 1:
            switch (row) {
                case 0: {
                    const int s = number(n), at = place87(n);
                    push87();
                    vmov(number(0), s);
                    if (wholes >> at & 1) {
                        vmov(WHOLE + place87(0), WHOLE + at);
                        wholes |= uint8_t(1 << place87(0));
                    }
                    return;
                }
                case 1: {
                    if (!n) return;
                    vmov(V0, number(0));
                    vmov(number(0), number(n));
                    vmov(number(n), V0);
                    const int a = place87(0), other = place87(n);
                    const bool first = wholes >> a & 1, second = wholes >> other & 1;
                    if (first || second) {
                        vmov(V0, WHOLE + a);
                        vmov(WHOLE + a, WHOLE + other);
                        vmov(WHOLE + other, V0);
                    }
                    changed(0);
                    changed(n);
                    if (first) wholes |= uint8_t(1 << other);
                    if (second) wholes |= uint8_t(1 << a);
                    return;
                }
                case 2: return;
                case 3: vmov(number(n), number(0)); changed(n); return pop87();
            }
            switch (low) {
                case 0xE0: changed(0); return v2(alone(true, 2), number(0), number(0));
                case 0xE1: changed(0); return v2(alone(true, 1), number(0), number(0));
                case 0xE4: vzero(V0); return compare87(number(0), V0);
                case 0xE8: return constant(0x3FF0000000000000);
                case 0xE9: return constant(0x400A934F0979A371);
                case 0xEA: return constant(0x3FF71547652B82FE);
                case 0xEB: return constant(0x400921FB54442D18);
                case 0xEC: return constant(0x3FD34413509F79FF);
                case 0xED: return constant(0x3FE62E42FEFA39EF);
                case 0xEE: return constant(0);
                case 0xF6: top = (top - 1) & 7; return;
                case 0xF7: top = (top + 1) & 7; return;
                case 0xFA: changed(0); return v2(alone(true, 3), number(0), number(0));
                case 0xFC: round87(); changed(0); return vmov(number(0), V0);
                case 0xE5: case 0xF0: case 0xF5: case 0xF8: case 0xFD: case 0xFE: case 0xFF: return help87(uint32_t(low));
                case 0xF1: case 0xF3: case 0xF9: help87(uint32_t(low)); return pop87();
                case 0xF2: case 0xF4: case 0xFB: help87(uint32_t(low)); return push87();
            }
            return leave(Stop::Unknown, i.pc);
        case 2: case 3: {
            if (low == 0xE9 && group == 2) {
                compare87(number(0), number(1));
                pop87();
                return pop87();
            }
            if (group == 3 && (row == 5 || row == 6)) return compareSingles(true, number(0), number(n));
            if (group == 3 && low == 0xE3) {
                movImm(T0, 0x37F);
                str(2, T0, STATE, FIELD(control));
                str(2, ZR, STATE, FIELD(status));
                top = 0;
                wholes = 0;
                return;
            }
            if (low == 0xE2 || (group == 3 && row == 4)) return;
            if (row > 3) return leave(Stop::Unknown, i.pc);
            const int to = number(0), s = number(n);
            changed(0);
            if (row == 3) {
                Label skip;
                oddParity(T0);
                if (group == 3) tbz(T0, 0, skip);
                else tbnz(T0, 0, skip);
                vmov(to, s);
                return bind(skip);
            }
            const Cond c = condition(2 + 2 * row);
            return chooseFloat(true, to, s, to, group == 3 ? opposite(c) : c);
        }
        case 5:
            switch (row) {
                case 0: return;
                case 2: case 3:
                    vmov(number(n), number(0));
                    changed(n);
                    return row == 3 ? pop87() : void();
                case 4: case 5:
                    compare87(number(0), number(n));
                    return row == 5 ? pop87() : void();
            }
            return leave(Stop::Unknown, i.pc);
        default:
            if (low == 0xE0) {
                ldr(2, T0, STATE, FIELD(status));
                movImm(T1, uint64_t(top) << 11);
                orr(false, T0, T0, T1);
                return bfi(options.wide, HOST[0], T0, 0, 16);
            }
            if (row == 5 || row == 6) {
                compareSingles(true, number(0), number(n));
                return pop87();
            }
            if (row == 0) return pop87();
            return leave(Stop::Unknown, i.pc);
    }
}

// Afterwards the top may be anywhere, so what comes next is looked up anew.
void Translator::restoreFloat(const Instruction& i) {
    const Reg where = wholePlace(i);
    str(3, where, STATE, FIELD(argument));
    storeTop();
    help(helpFloat, i.code == 0xAE ? i.kind == 5 ? LOAD_PARTS : LOAD_ALL : i.code == 0x120 ? LOAD_ENVIRONMENT : LOAD_FLOAT);
    movImm(PLACE, i.next());
    jump(shared.lookup);
}

}  // namespace cpu
