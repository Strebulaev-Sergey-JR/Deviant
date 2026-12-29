#include "x86.h"

#include <cstring>
#include <utility>

namespace cpu {

bool Instruction::endsBlock() const {
    switch (op) {
        case Op::Unknown: case Op::Jump: case Op::JumpTo: case Op::Call: case Op::CallTo: case Op::Return:
        case Op::Breakpoint: case Op::Interrupt: case Op::Syscall: case Op::Trap: case Op::RestoreFloat: return true;
        default: return false;
    }
}

uint8_t conditionReads(int condition) {
    static const uint8_t reads[8] = {OF, CF, ZF, CF | ZF, SF, PF, SF | OF, SF | OF | ZF};
    return reads[condition >> 1 & 7];
}

namespace {

constexpr uint8_t ARITHMETIC = ALL_FLAGS;

struct Reader {
    const uint8_t* start;
    const uint8_t* at;
    const uint8_t* end;
    bool wide;
    Instruction i;

    bool narrow = false;   // the 66 prefix
    bool shortAddress = false;
    int rex = 0;           // the prefix itself, or none
    bool failed = false;
    int modrmReg = 0;

    template <class T> T take() {
        T value = 0;
        if (size_t(end - at) < sizeof(T)) {
            failed = true;
            return value;
        }
        memcpy(&value, at, sizeof(T));
        at += sizeof(T);
        return value;
    }

    bool rexW() const { return rex & 8; }
    int wordSize() const { return rexW() ? 8 : narrow ? 2 : 4; }
    int stackSize() const { return narrow ? 2 : wide ? 8 : 4; }

    Operand registerOperand(int number, int size) const {
        // Without a REX prefix, numbers 4 to 7 name the second bytes of the first four registers.
        if (size == 1 && !rex && number >= 4) return {Operand::High, int8_t(number - 4)};
        return Operand::of(number);
    }

    // Reads the byte that names a register and a place. `size` tells how to read a register there.
    Operand place(int size) {
        const uint8_t modrm = take<uint8_t>();
        const int mod = modrm >> 6, low = modrm & 7;
        modrmReg = (modrm >> 3 & 7) | (rex & 4) << 1;
        if (mod == 3) return registerOperand(low | (rex & 1) << 3, size);
        if (shortAddress && !wide) {
            // Addresses of 16 bits.
            static const int8_t bases[8] = {3, 3, 5, 5, 6, 7, 5, 3}, indices[8] = {6, 7, 6, 7, -1, -1, -1, -1};
            Address& a = i.address;
            a.small = true;
            const bool alone = mod == 0 && low == 6;
            if (!alone) {
                a.base = bases[low];
                a.index = indices[low];
            }
            if (mod == 1) a.offset = take<int8_t>();
            if (mod == 2 || alone) a.offset = take<uint16_t>();
            return {Operand::Memory, 0};
        }
        Address& a = i.address;
        a.wide = wide && !shortAddress;
        if (low == 4) {
            const uint8_t sib = take<uint8_t>();
            const int index = (sib >> 3 & 7) | (rex & 2) << 2;
            if (index != 4) {
                a.index = int8_t(index);
                a.scale = sib >> 6;
            }
            if ((sib & 7) == 5 && mod == 0) a.offset = take<int32_t>();
            else a.base = int8_t((sib & 7) | (rex & 1) << 3);
        } else if (low == 5 && mod == 0) {
            a.offset = take<int32_t>();
            a.relative = wide;
        } else {
            a.base = int8_t(low | (rex & 1) << 3);
        }
        if (mod == 1) a.offset = take<int8_t>();
        if (mod == 2) a.offset = take<int32_t>();
        return {Operand::Memory, 0};
    }

    int64_t immediate(int size) {
        switch (size) {
            case 1: return take<int8_t>();
            case 2: return take<int16_t>();
            default: return take<int32_t>();
        }
    }

    // Taken from the stack, a selector is only thrown away: there is no other to choose.
    void segmentOnStack(bool take, int selector) {
        i.size = uint8_t(stackSize());
        if (take) {
            i.op = Op::Lea;
            i.size = wide ? 8 : 4;
            i.to = Operand::of(4);
            i.from = {Operand::Memory, 0};
            i.address = {};
            i.address.base = 4;
            i.address.wide = wide;
            i.address.offset = stackSize();
        } else {
            i.op = Op::Push;
            i.from = {Operand::Immediate, 0};
            i.immediate = selector;
        }
    }

    void constant(int size) {
        i.from = {Operand::Immediate, 0};
        i.immediate = immediate(size);
    }

    void flags(uint8_t reads, uint8_t writes, uint8_t vague = 0) {
        i.reads = reads;
        i.writes = writes;
        i.vague = vague;
    }

    void alu(AluOp op) {
        i.op = Op::Alu;
        i.kind = uint8_t(op);
        const bool logic = op == AluOp::And || op == AluOp::Or || op == AluOp::Xor;
        flags(op == AluOp::Adc || op == AluOp::Sbb ? CF : 0, logic ? ALL_FLAGS & ~AF : ARITHMETIC, logic ? AF : 0);
    }

    void condition(Op op, int kind) {
        i.op = op;
        i.kind = uint8_t(kind);
        i.reads = conditionReads(kind);
    }

    // The register is one side and the place is the other.
    void registerAndPlace(int size, bool toRegister) {
        i.size = uint8_t(size);
        const Operand there = place(size);
        const Operand here = registerOperand(modrmReg, size);
        i.to = toRegister ? here : there;
        i.from = toRegister ? there : here;
    }

    void jump(Op op, int size) {
        i.op = op;
        const int64_t distance = immediate(size);
        i.target = i.pc + uint64_t(at - start) + uint64_t(distance);
        if (!wide) i.target &= 0xFFFFFFFF;
    }

    void shift(int size, bool byCount, int count) {
        i.op = Op::Shift;
        i.size = uint8_t(size);
        i.to = place(size);
        i.kind = uint8_t(modrmReg & 7);
        if (i.kind == uint8_t(ShiftOp::Shl2)) i.kind = uint8_t(ShiftOp::Shl);
        i.byCount = byCount;
        i.immediate = byCount ? 0 : count < 0 ? take<uint8_t>() : count;
        i.immediate &= size == 8 ? 63 : 31;
        const bool rotates = i.kind < uint8_t(ShiftOp::Shl);
        const bool throughCarry = i.kind == uint8_t(ShiftOp::Rcl) || i.kind == uint8_t(ShiftOp::Rcr);
        if (!byCount && i.immediate == 0) {
            flags(0, 0);
            return;
        }
        const bool once = !byCount && i.immediate == 1;
        const bool beyond = !rotates && (byCount ? size < 4 : i.immediate >= size * 8);
        flags(throughCarry ? CF : 0, rotates ? CF | OF : ALL_FLAGS & ~AF, uint8_t((rotates ? 0 : AF) | (once ? 0 : OF) | (beyond ? CF : 0)));
        i.maybe = byCount || (throughCarry && size < 4);
    }

    void shiftDouble(bool right, bool byCount) {
        registerAndPlace(wordSize(), false);
        i.op = Op::ShiftDouble;
        i.right = right;
        i.byCount = byCount;
        i.immediate = byCount ? 0 : take<uint8_t>() & (i.size == 8 ? 63 : 31);
        if (!byCount && i.immediate == 0) return;
        const bool once = !byCount && i.immediate == 1;
        // Of 16 bits a longer shift than that leaves nothing defined.
        const bool beyond = i.size == 2 && (byCount || i.immediate > 16);
        flags(0, ALL_FLAGS & ~AF, uint8_t(AF | (once ? 0 : OF) | (beyond ? CF | PF | ZF | SF : 0)));
        i.maybe = byCount;
    }

    void bit(BitOp op) {
        i.op = Op::BitTest;
        i.kind = uint8_t(op);
        flags(0, CF, OF | SF | AF | PF);
    }

    void string(Op op, int size) {
        i.op = op;
        i.size = uint8_t(size);
        i.address.wide = wide && !shortAddress;
        if (shortAddress) failed = true;
        if (op == Op::ScanString || op == Op::CompareString) {
            flags(0, ALL_FLAGS);
            i.maybe = i.repeat || i.repeatNot;
        }
    }

    bool vector(int code);
    void floating(uint8_t code);
    void one(uint8_t code);
    void two(uint8_t code);
    void vex(uint8_t first);
    bool newer(int code, bool both);
    void bits(int code, int prefix);
};

void Reader::one(uint8_t code) {
    const int size = code & 1 ? wordSize() : 1;
    if (code < 0x40 && (code & 7) < 6) {
        const AluOp op = AluOp(code >> 3);
        if ((code & 7) < 4) {
            registerAndPlace(size, code & 2);
        } else {
            i.size = uint8_t(size);
            i.to = Operand::of(0);
            constant(size);
        }
        return alu(op);
    }
    switch (code) {
        case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x07: case 0x17: case 0x1F: {
            if (wide) return;
            static const int selectors[4] = {0x2B, 0x23, 0x2B, 0x2B};
            return segmentOnStack(code & 1, selectors[code >> 3]);
        }
        case 0x27: case 0x2F: case 0x37: case 0x3F: case 0xD4: case 0xD5:
            if (wide) return;
            i.op = Op::Decimal;
            i.code = code;
            if (code >= 0xD4) i.immediate = take<uint8_t>();
            return flags(CF | AF, ALL_FLAGS);
        case 0x6C: case 0x6D: case 0x6E: case 0x6F: case 0xEC: case 0xED: case 0xEE: case 0xEF: case 0xFA: case 0xFB: case 0xF1:
            i.op = Op::Trap;
            return;
        case 0xE4: case 0xE5: case 0xE6: case 0xE7: take<uint8_t>(); i.op = Op::Trap; return;
        case 0x8C:
            // Windows gives the same selectors to every program.
            i.size = 2;
            i.to = place(2);
            if (i.to.kind == Operand::Register) i.size = uint8_t(wordSize());
            i.from = {Operand::Immediate, 0};
            i.immediate = (modrmReg & 7) == 1 ? (wide ? 0x33 : 0x23) : (modrmReg & 7) == 4 ? 0x53 : 0x2B;
            i.op = Op::Mov;
            return;
        case 0x8E: place(2); i.op = Op::Nop; i.to = {}; return;
        case 0xC8:
            i.immediate = take<uint16_t>();
            if (take<uint8_t>() == 0 && !narrow) i.op = Op::Enter;
            return;
        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
            i.op = code & 8 ? Op::Dec : Op::Inc;
            i.size = uint8_t(wordSize());
            i.to = Operand::of(code & 7);
            return flags(0, ALL_FLAGS & ~CF);
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
            i.op = Op::Push;
            i.size = uint8_t(stackSize());
            i.from = Operand::of((code & 7) | (rex & 1) << 3);
            return;
        case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
            i.op = Op::Pop;
            i.size = uint8_t(stackSize());
            i.to = Operand::of((code & 7) | (rex & 1) << 3);
            return;
        case 0x60: case 0x61:
            if (wide || narrow) return;
            i.op = code == 0x60 ? Op::PushAll : Op::PopAll;
            return;
        case 0x63:
            if (!wide) return;
            i.size = uint8_t(wordSize());
            i.from = place(4);
            i.fromSize = 4;
            i.to = Operand::of(modrmReg);
            i.op = i.size == 8 ? Op::MoveSign : Op::Unknown;
            return;
        case 0x68: case 0x6A:
            i.op = Op::Push;
            i.size = uint8_t(stackSize());
            return constant(code == 0x6A ? 1 : i.size);
        case 0x69: case 0x6B: {
            i.size = uint8_t(wordSize());
            const Operand from = place(i.size);
            i.to = Operand::of(modrmReg);
            constant(code == 0x6B ? 1 : i.size);
            i.from = from;
            i.op = Op::Imul;
            i.fromSize = 1;  // there is a constant to multiply with
            return flags(0, CF | OF, SF | ZF | AF | PF);
        }
        case 0x80: case 0x81: case 0x82: case 0x83:
            if (code == 0x82 && wide) return;
            i.size = uint8_t(size);
            i.to = place(size);
            constant(code == 0x81 ? size : 1);
            return alu(AluOp(modrmReg & 7));
        case 0x84: case 0x85:
            registerAndPlace(size, false);
            i.op = Op::Test;
            return flags(0, ALL_FLAGS & ~AF, AF);
        case 0x86: case 0x87:
            registerAndPlace(size, false);
            i.op = Op::Exchange;
            return;
        case 0x88: case 0x89: case 0x8A: case 0x8B:
            registerAndPlace(size, code & 2);
            i.op = Op::Mov;
            return;
        case 0x8D:
            registerAndPlace(size, true);
            i.op = i.from.kind == Operand::Memory ? Op::Lea : Op::Unknown;
            return;
        case 0x8F:
            i.size = uint8_t(stackSize());
            i.to = place(i.size);
            i.op = (modrmReg & 7) == 0 ? Op::Pop : Op::Unknown;
            return;
        case 0x90:
            if (!(rex & 1)) {
                i.op = Op::Nop;
                i.kind = i.repeat ? 1 : 0;   // F3 90 is pause
                return;
            }
            [[fallthrough]];
        case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
            i.op = Op::Exchange;
            i.size = uint8_t(wordSize());
            i.to = Operand::of(0);
            i.from = Operand::of((code & 7) | (rex & 1) << 3);
            return;
        case 0x98: case 0x99:
            i.op = code == 0x98 ? Op::Widen : Op::WidenPair;
            i.size = uint8_t(wordSize());
            return;
        case 0x9B: i.op = Op::Nop; return;
        case 0x9C:
            i.op = Op::PushFlags;
            i.size = uint8_t(stackSize());
            return flags(ALL_FLAGS, 0);
        case 0x9D:
            i.op = Op::PopFlags;
            i.size = uint8_t(stackSize());
            return flags(0, ALL_FLAGS);
        case 0x9E: i.op = Op::StoreAh; return flags(0, ALL_FLAGS & ~OF);
        case 0x9F: i.op = Op::LoadAh; return flags(ALL_FLAGS & ~OF, 0);
        case 0xA0: case 0xA1: case 0xA2: case 0xA3: {
            i.op = Op::Mov;
            i.size = uint8_t(size);
            i.address.wide = wide && !shortAddress;
            i.address.offset = i.address.wide ? take<int64_t>() : wide || !shortAddress ? take<int32_t>() : take<uint16_t>();
            const Operand there = {Operand::Memory, 0};
            i.to = code & 2 ? there : Operand::of(0);
            i.from = code & 2 ? Operand::of(0) : there;
            return;
        }
        case 0xA4: case 0xA5: return string(Op::MoveString, size);
        case 0xA6: case 0xA7: return string(Op::CompareString, size);
        case 0xAA: case 0xAB: return string(Op::StoreString, size);
        case 0xAC: case 0xAD: return string(Op::LoadString, size);
        case 0xAE: case 0xAF: return string(Op::ScanString, size);
        case 0xA8: case 0xA9:
            i.op = Op::Test;
            i.size = uint8_t(size);
            i.to = Operand::of(0);
            constant(size);
            return flags(0, ALL_FLAGS & ~AF, AF);
        case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
            i.op = Op::Mov;
            i.size = 1;
            i.to = registerOperand((code & 7) | (rex & 1) << 3, 1);
            return constant(1);
        case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
            i.op = Op::Mov;
            i.size = uint8_t(wordSize());
            i.to = Operand::of((code & 7) | (rex & 1) << 3);
            constant(i.size == 8 ? 4 : i.size);
            if (i.size == 8) i.immediate = int64_t(uint32_t(i.immediate) | uint64_t(take<uint32_t>()) << 32);
            return;
        case 0xC0: case 0xC1: return shift(size, false, -1);
        case 0xD0: case 0xD1: return shift(size, false, 1);
        case 0xD2: case 0xD3: return shift(size, true, 0);
        case 0xC2: case 0xC3:
            i.op = Op::Return;
            i.immediate = code == 0xC2 ? take<uint16_t>() : 0;
            return;
        case 0xC6: case 0xC7:
            i.size = uint8_t(size);
            i.to = place(size);
            constant(size);
            i.op = (modrmReg & 7) == 0 ? Op::Mov : Op::Unknown;
            return;
        case 0xC9:
            i.op = Op::Leave;
            i.size = uint8_t(stackSize());
            return;
        case 0xCC: i.op = Op::Breakpoint; return;
        case 0xCD: i.op = Op::Interrupt; i.immediate = take<uint8_t>(); return;
        case 0xD7:
            if (shortAddress) return;
            i.op = Op::Translate;
            i.address.wide = wide;
            return;
        case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF: return floating(code);
        case 0xE0: case 0xE1: case 0xE2:
            if (shortAddress) return;
            jump(Op::Loop, 1);
            i.kind = code & 3;  // while not equal, while equal, always
            i.reads = code == 0xE2 ? 0 : ZF;
            return;
        case 0xE3:
            jump(Op::JumpIfZeroCount, 1);
            i.size = wide && !shortAddress ? 8 : 4;
            if (shortAddress && !wide) i.op = Op::Unknown;
            return;
        case 0xE8: return jump(Op::Call, 4);
        case 0xE9: return jump(Op::Jump, 4);
        case 0xEB: return jump(Op::Jump, 1);
        case 0xF4: i.op = Op::Trap; return;
        case 0xF5: i.op = Op::FlipCarry; return flags(CF, CF);
        case 0xF8: i.op = Op::ClearCarry; return flags(0, CF);
        case 0xF9: i.op = Op::SetCarry; return flags(0, CF);
        case 0xFC: i.op = Op::ClearDirection; return;
        case 0xFD: i.op = Op::SetDirection; return;
        case 0xF6: case 0xF7:
            i.size = uint8_t(size);
            i.to = place(size);
            switch (modrmReg & 7) {
                case 0: case 1:
                    constant(size);
                    i.op = Op::Test;
                    return flags(0, ALL_FLAGS & ~AF, AF);
                case 2: i.op = Op::Not; return;
                case 3: i.op = Op::Neg; return flags(0, ALL_FLAGS);
                case 4: i.op = Op::Mul; return flags(0, CF | OF, SF | ZF | AF | PF);
                case 5: i.op = Op::ImulWide; return flags(0, CF | OF, SF | ZF | AF | PF);
                case 6: i.op = Op::Div; return flags(0, 0, ALL_FLAGS);
                case 7: i.op = Op::Idiv; return flags(0, 0, ALL_FLAGS);
            }
            return;
        case 0xFE: case 0xFF:
            i.size = uint8_t(size);
            i.to = place(size);
            switch (modrmReg & 7) {
                case 0: i.op = Op::Inc; return flags(0, ALL_FLAGS & ~CF);
                case 1: i.op = Op::Dec; return flags(0, ALL_FLAGS & ~CF);
                case 2: case 4: case 6:
                    if (code == 0xFE) return;
                    i.op = (modrmReg & 7) == 2 ? Op::CallTo : (modrmReg & 7) == 4 ? Op::JumpTo : Op::Push;
                    i.size = uint8_t(stackSize());
                    i.from = i.to;
                    i.to = {};
                    return;
            }
            return;
    }
}

// Instructions of the x87 unit. Their meaning depends on the whole second byte.
void Reader::floating(uint8_t code) {
    const uint8_t modrm = at < end ? *at : 0;
    const Operand there = place(4);
    i.op = Op::Float;
    i.code = uint16_t((code & 7) << 8 | modrm);
    if (modrm < 0xC0) {
        i.code &= 0x738;
        i.to = there;
        if (i.code == 0x120 || i.code == 0x520) i.op = Op::RestoreFloat;
        return;
    }
    const int row = i.code & 0x7F8;
    if (row == 0x3E8 || row == 0x3F0 || row == 0x7E8 || row == 0x7F0) flags(0, ALL_FLAGS);
    else if ((code == 0xDA || code == 0xDB) && modrm < 0xE0) flags(conditionReads((modrm >> 3 & 3) == 3 ? 10 : 2 + 2 * (modrm >> 3 & 3)), 0);
}

// Instructions on vectors of 16 bytes and on the 8 bytes of MMX. The size is that of the operand
// in memory, except where a general register takes part: then it is the size of that one.
bool Reader::vector(int code) {
    const int prefix = i.repeatNot ? PF2 : i.repeat ? PF3 : narrow ? P66 : 0;
    const int low = code & 0xFF, table = code & (M38 | M3A), which = code | prefix;
    const bool media = prefix == 0;
    const auto done = [&](int size, bool store = false) {
        i.op = Op::Vector;
        i.code = uint16_t(which);
        i.size = uint8_t(size);
        if (store) std::swap(i.to, i.from);
        return true;
    };
    const auto vectors = [&](int size, bool store = false) {
        const Operand there = place(16);
        i.from = there.kind == Operand::Register ? Operand{Operand::Vector, there.reg} : there;
        i.to = {Operand::Vector, int8_t(modrmReg)};
        return done(size, store);
    };
    // The same on 8 bytes without a prefix, and on 16 with one.
    const auto either = [&](int size = 0) {
        if (!media) return prefix == P66 && vectors(size ? size : 16);
        vectors(size ? size : 8);
        if (i.from.kind == Operand::Vector) i.from = {Operand::Media, int8_t(i.from.reg & 7)};
        i.to = {Operand::Media, int8_t(modrmReg & 7)};
        return true;
    };
    const auto constant = [&] {
        i.immediate = take<uint8_t>();
        return true;
    };
    const auto toGeneral = [&](int size) {
        i.to = Operand::of(modrmReg);
        i.size = uint8_t(size);
        return true;
    };
    const int scalar = prefix == PF3 ? 4 : prefix == PF2 ? 8 : 16;

    if (table == M38) {
        if (low <= 0x0B || (low >= 0x1C && low <= 0x1E)) return either();
        if (prefix != P66) return false;
        switch (low) {
            case 0x17:
                vectors(16);
                flags(0, ALL_FLAGS);
                return true;
            case 0x20: case 0x23: case 0x25: case 0x30: case 0x33: case 0x35: return vectors(8);
            case 0x21: case 0x24: case 0x31: case 0x34: return vectors(4);
            case 0x22: case 0x32: return vectors(2);
            case 0x10: case 0x14: case 0x15: case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x37: case 0x40: case 0x41:
            case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
                return vectors(16);
        }
        return low >= 0x38 && low <= 0x3F && vectors(16);
    }
    if (table == M3A) {
        if (low == 0x0F) return either() && constant();
        if (prefix != P66) return false;
        switch (low) {
            case 0x0A: return vectors(4) && constant();
            case 0x0B: return vectors(8) && constant();
            case 0x08: case 0x09: case 0x0C: case 0x0D: case 0x0E: case 0x40: case 0x41: case 0x42: case 0x44: case 0xDF:
                return vectors(16) && constant();
            case 0x60: case 0x61: case 0x62: case 0x63:
                vectors(16);
                flags(0, ALL_FLAGS);
                return constant();
            case 0x21: return vectors(4) && constant();
            case 0x14: case 0x15: case 0x16: case 0x17: case 0x20: case 0x22: {
                // Between a vector and a general register or memory.
                const int size = low == 0x14 || low == 0x20 ? 1 : low == 0x15 ? 2 : low != 0x17 && rexW() ? 8 : 4;
                const Operand there = place(4);
                i.from = there;
                i.to = {Operand::Vector, int8_t(modrmReg)};
                return done(size, low < 0x20) && constant();
            }
        }
        return false;
    }

    switch (low) {
        case 0x10: return vectors(scalar);
        case 0x11: return vectors(scalar, true);
        case 0x12: return vectors(prefix == PF3 ? 16 : 8);
        case 0x13: case 0x17: return prefix <= P66 && vectors(8, true);
        case 0x16: return prefix != PF2 && vectors(prefix == PF3 ? 16 : 8);
        case 0x14: case 0x15: case 0x28: case 0x54: case 0x55: case 0x56: case 0x57: return prefix <= P66 && vectors(16);
        case 0x29: case 0x2B: return prefix <= P66 && vectors(16, true);
        case 0x2A: {
            if (prefix <= P66) {
                vectors(8);
                if (i.from.kind == Operand::Vector) i.from = {Operand::Media, int8_t(i.from.reg & 7)};
                return true;
            }
            i.from = place(4);
            i.to = {Operand::Vector, int8_t(modrmReg)};
            return done(rexW() ? 8 : 4);
        }
        case 0x2C: case 0x2D:
            vectors(prefix == P66 ? 16 : prefix == PF3 ? 4 : 8);
            i.fromSize = i.size;
            if (prefix > P66) return toGeneral(rexW() ? 8 : 4);
            i.to = {Operand::Media, int8_t(modrmReg & 7)};
            return true;
        case 0x2E: case 0x2F:
            if (prefix > P66) return false;
            flags(0, ALL_FLAGS);
            return vectors(prefix ? 8 : 4);
        case 0x50: return prefix <= P66 && vectors(16) && i.from.kind == Operand::Vector && toGeneral(4);
        case 0x52: case 0x53: return (prefix == 0 || prefix == PF3) && vectors(scalar);
        case 0x51: case 0x58: case 0x59: case 0x5C: case 0x5D: case 0x5E: case 0x5F: return vectors(scalar);
        case 0x5A: return vectors(prefix == 0 ? 8 : scalar);
        case 0x5B: return prefix != PF2 && vectors(16);
        case 0x60: case 0x61: case 0x62: return either(media ? 4 : 16);
        case 0x6C: case 0x6D: return prefix == P66 && vectors(16);
        case 0x6E: case 0x7E: {
            if (low == 0x7E && prefix == PF3) return vectors(8);
            if (prefix > P66) return false;
            i.from = place(4);
            i.to = {media ? Operand::Media : Operand::Vector, int8_t(media ? modrmReg & 7 : modrmReg)};
            return done(rexW() ? 8 : 4, low == 0x7E);
        }
        case 0x6F: return prefix == PF3 ? vectors(16) : either();
        case 0x7F:
            if (prefix == PF3) return vectors(16, true);
            if (!either()) return false;
            std::swap(i.to, i.from);
            return true;
        case 0x70:
            if (prefix <= P66) return either() && constant();
            return vectors(16) && constant();
        case 0x71: case 0x72: case 0x73: {
            if (!either() || i.from.kind == Operand::Memory) return false;
            i.to = i.from;
            i.kind = modrmReg & 7;
            const bool known = i.kind == 2 || i.kind == 6 || (low < 0x73 && i.kind == 4) || (low == 0x73 && !media && (i.kind & 3) == 3);
            return constant() && known;
        }
        case 0x77: return media && done(8);
        case 0x7C: case 0x7D: case 0xD0: return (prefix == P66 || prefix == PF2) && vectors(16);
        case 0xC2: return vectors(scalar) && constant();
        case 0xC6: return prefix <= P66 && vectors(16) && constant();
        case 0xC4: {
            if (prefix > P66) return false;
            i.from = place(4);
            i.to = {media ? Operand::Media : Operand::Vector, int8_t(media ? modrmReg & 7 : modrmReg)};
            return done(2) && constant();
        }
        case 0xC5: return either() && i.from.kind != Operand::Memory && toGeneral(4) && constant();
        case 0xD7: return either() && i.from.kind != Operand::Memory && toGeneral(4);
        case 0xD6:
            if (prefix == P66) return vectors(8, true);
            if (prefix == 0 || !vectors(8) || i.from.kind == Operand::Memory) return false;
            if (prefix == PF3) i.from = {Operand::Media, int8_t(i.from.reg & 7)};
            else i.to = {Operand::Media, int8_t(i.to.reg & 7)};
            return true;
        case 0xE6: return prefix != 0 && vectors(prefix == PF3 ? 8 : 16);
        case 0xE7:
            if (!either()) return false;
            std::swap(i.to, i.from);
            return i.to.kind == Operand::Memory;
        case 0xF0: return prefix == PF2 && vectors(16);
        case 0xF7: return either() && i.from.kind != Operand::Memory;
        case 0xFF: return false;
    }
    return (low >= 0x60 && low <= 0x76) || low >= 0xD1 ? either() : false;
}

void Reader::two(uint8_t code) {
    const int size = code & 1 ? wordSize() : 1;
    if (code == 0x38 || code == 0x3A) {
        const int which = take<uint8_t>() | (code == 0x38 ? M38 : M3A);
        if (which == (M38 | 0xF0) || which == (M38 | 0xF1)) {
            if (i.repeatNot) {
                i.size = uint8_t(which & 1 ? wordSize() : 1);
                i.from = place(i.size);
                i.to = Operand::of(modrmReg);
                i.op = Op::CheckSum;
            } else {
                registerAndPlace(wordSize(), !(which & 1));
                i.op = Op::SwapMove;
            }
        } else {
            vector(which);
        }
        return;
    }
    if (vector(code)) return;
    switch (code) {
        case 0x05: i.op = wide ? Op::Syscall : Op::Unknown; return;
        case 0x0B: i.op = Op::Trap; return;
        case 0x0D: case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
            place(4);
            i.op = Op::Nop;
            return;
        case 0x31: i.op = Op::TimeStamp; return;
        case 0xA2: i.op = Op::CpuId; return;
        case 0x01:
            switch (take<uint8_t>()) {
                case 0xD0: i.op = Op::ControlRegister; return;
                case 0xF9: i.op = Op::TimeStamp; i.kind = 1; return;
            }
            return;
        case 0xA0: case 0xA1: case 0xA8: case 0xA9: return segmentOnStack(code & 1, code < 0xA8 ? 0x53 : 0x2B);
        case 0xA3: case 0xAB: case 0xB3: case 0xBB:
            registerAndPlace(wordSize(), false);
            return bit(BitOp(code >> 3 & 3));
        case 0xBA:
            i.size = uint8_t(wordSize());
            i.to = place(i.size);
            i.from = {Operand::Immediate, 0};
            i.immediate = take<uint8_t>() & (i.size * 8 - 1);
            if ((modrmReg & 7) < 4) return;
            return bit(BitOp(modrmReg & 3));
        case 0xA4: return shiftDouble(false, false);
        case 0xA5: return shiftDouble(false, true);
        case 0xAC: return shiftDouble(true, false);
        case 0xAD: return shiftDouble(true, true);
        case 0xAE: {
            const Operand there = place(4);
            i.kind = modrmReg & 7;
            if (there.kind == Operand::Register) {
                if (i.kind >= 5) i.op = Op::Fence;
                return;
            }
            if (i.kind == 7) i.op = Op::Nop;  // only clears a line of the cache
            if (i.kind == 7) return;
            i.to = there;
            i.code = code;
            i.op = i.kind == 1 || i.kind == 5 ? Op::RestoreFloat : Op::Vector;
            return;
        }
        case 0xAF:
            registerAndPlace(wordSize(), true);
            i.op = Op::Imul;
            return flags(0, CF | OF, SF | ZF | AF | PF);
        case 0xB0: case 0xB1:
            registerAndPlace(size, false);
            i.op = Op::CompareExchange;
            return flags(0, ALL_FLAGS);
        case 0xB6: case 0xB7: case 0xBE: case 0xBF: {
            i.fromSize = code & 1 ? 2 : 1;
            i.size = uint8_t(wordSize());
            i.from = place(i.fromSize);
            i.to = Operand::of(modrmReg);
            i.op = code & 8 ? Op::MoveSign : Op::MoveZero;
            return;
        }
        case 0xB8:
            if (!i.repeat) return;
            registerAndPlace(wordSize(), true);
            i.op = Op::CountBits;
            return flags(0, ALL_FLAGS);
        case 0xBC: case 0xBD:
            registerAndPlace(wordSize(), true);
            if (i.repeat) {
                i.op = code == 0xBC ? Op::TrailingZeros : Op::LeadingZeros;
                return flags(0, CF | ZF, OF | SF | PF | AF);
            }
            i.op = code == 0xBC ? Op::ScanForward : Op::ScanReverse;
            return flags(0, ZF, CF | OF | SF | AF | PF);
        case 0xC0: case 0xC1:
            registerAndPlace(size, false);
            i.op = Op::ExchangeAdd;
            return flags(0, ALL_FLAGS);
        case 0xC3:
            registerAndPlace(wordSize(), false);
            if (i.to.kind == Operand::Memory) i.op = Op::Mov;
            return;
        case 0xC7:
            i.size = rexW() ? 8 : 4;
            i.to = place(i.size);
            if ((modrmReg & 7) != 1 || i.to.kind != Operand::Memory) return;
            i.op = Op::CompareExchangePair;
            return flags(0, ZF);
        case 0xC8: case 0xC9: case 0xCA: case 0xCB: case 0xCC: case 0xCD: case 0xCE: case 0xCF:
            i.op = Op::SwapBytes;
            i.size = rexW() ? 8 : 4;
            i.to = Operand::of((code & 7) | (rex & 1) << 3);
            return;
    }
    if (code >= 0x40 && code < 0x50) {
        registerAndPlace(wordSize(), true);
        return condition(Op::MoveIf, code & 15);
    }
    if (code >= 0x80 && code < 0x90) {
        jump(Op::JumpIf, 4);
        return condition(Op::JumpIf, code & 15);
    }
    if (code >= 0x90 && code < 0xA0) {
        i.size = 1;
        i.to = place(1);
        return condition(Op::SetIf, code & 15);
    }
}

// Whether one of the older instructions has no register more in its AVX form.
bool alone(int code) {
    const int low = code & 0xFF, prefix = code & 0x300;
    if (code & M38) return (low >= 0x1C && low <= 0x25) || low == 0x2A || (low >= 0x30 && low <= 0x35) || low == 0x17 || low == 0x41 || low == 0xDB;
    if (code & M3A) return low == 0x08 || low == 0x09 || (low >= 0x14 && low <= 0x17) || low >= 0x60;
    switch (low) {
        case 0x10: case 0x11: case 0x51: case 0x52: case 0x53: case 0x5A: return prefix <= P66;
        case 0x12: case 0x16: return prefix > P66;
        case 0x13: case 0x17: case 0x28: case 0x29: case 0x2B: case 0x2C: case 0x2D: case 0x2E: case 0x2F: case 0x50: case 0x5B:
        case 0x6E: case 0x6F: case 0x70: case 0x7E: case 0x7F: case 0xC5: case 0xD6: case 0xD7: case 0xE6: case 0xE7: case 0xF0:
        case 0xF7: return true;
        default: return false;
    }
}

// Those that came with AVX, AVX2, FMA and F16C. Where one does the same as another under a second
// name, it is given the first.
bool Reader::newer(int code, bool both) {
    if ((code & 0x300) != P66) return false;
    const int low = code & 0xFF;
    const bool twice = i.twice;
    const auto vectors = [&](int size, int as, bool store = false) {
        const Operand there = place(16);
        i.from = there.kind == Operand::Register ? Operand{Operand::Vector, there.reg} : there;
        i.to = {Operand::Vector, int8_t(modrmReg)};
        i.op = Op::Wide;
        i.size = uint8_t(size);
        i.code = uint16_t(as);
        if (store) std::swap(i.to, i.from);
        return true;
    };
    const auto constant = [&] {
        i.immediate = take<uint8_t>();
        return true;
    };
    const auto unary = [&] {
        i.first = -1;
        return true;
    };
    if (code & M38) {
        switch (low) {
            case 0x0C: case 0x0D: case 0x45: case 0x46: case 0x47: return vectors(16, code);
            case 0x0E: case 0x0F:
                vectors(16, code);
                flags(0, ALL_FLAGS);
                return unary();
            case 0x13: return vectors(both ? 16 : 8, code) && unary();
            case 0x16: case 0x36: return both && vectors(16, M38 | P66 | 0x16);
            case 0x18: case 0x58: return vectors(4, M38 | P66 | 0x18) && unary();
            case 0x19: case 0x59: return vectors(8, M38 | P66 | 0x18) && unary();
            case 0x1A: case 0x5A: return both && vectors(16, M38 | P66 | 0x18) && i.from.kind == Operand::Memory && unary();
            case 0x78: return vectors(1, M38 | P66 | 0x18) && unary();
            case 0x79: return vectors(2, M38 | P66 | 0x18) && unary();
            case 0x2C: case 0x2D: case 0x8C:
                i.twice = low == 0x8C ? twice : low & 1;
                return vectors(16, M38 | P66 | 0x8C) && i.from.kind == Operand::Memory;
            case 0x2E: case 0x2F: case 0x8E:
                i.twice = low == 0x8E ? twice : low & 1;
                return vectors(16, M38 | P66 | 0x8E, true) && i.to.kind == Operand::Memory;
            case 0x90: case 0x91: case 0x92: case 0x93: {
                // The places are told by a vector, which takes the seat of the index.
                if (end - at < 2 || (at[0] & 7) != 4 || at[0] >= 0xC0) return false;
                const uint8_t sib = at[1];
                vectors(16, M38 | P66 | (low & ~2));
                i.address.index = -1;
                i.address.scale = 0;
                i.mask = int8_t((sib >> 3 & 7) | (rex & 2) << 2);
                i.kind = sib >> 6;
                return true;
            }
        }
        const int row = low >> 4, column = low & 15;
        if ((row == 9 || row == 0xA || row == 0xB) && column >= 6) {
            const bool single = column >= 8 && column & 1;
            return vectors(single ? twice ? 8 : 4 : 16, code);
        }
        return false;
    }
    if (!(code & M3A)) return false;
    switch (low) {
        case 0x00: case 0x01: return both && twice && vectors(16, M3A | P66) && unary() && constant();
        case 0x02: return vectors(16, M3A | P66 | 0x0C) && constant();
        case 0x04: return vectors(16, 0x70 | P66) && unary() && constant();
        case 0x05: return vectors(16, code) && unary() && constant();
        case 0x06: case 0x46: return both && vectors(16, M3A | P66 | 0x06) && constant();
        case 0x18: case 0x38: return both && vectors(16, M3A | P66 | 0x18) && constant();
        case 0x19: case 0x39: return both && vectors(16, M3A | P66 | 0x19, true) && unary() && constant();
        case 0x1D: return vectors(both ? 16 : 8, code, true) && unary() && constant();
        case 0x4A: case 0x4B: case 0x4C:
            vectors(16, code);
            constant();
            i.mask = int8_t(i.immediate >> 4 & (wide ? 15 : 7));
            return true;
    }
    return false;
}

// Those on general registers that came along with them.
void Reader::bits(int code, int prefix) {
    const int low = code & 0xFF;
    i.size = wide && i.twice ? 8 : 4;
    i.from = place(i.size);
    i.to = Operand::of(modrmReg);
    i.code = uint16_t(code | prefix);
    constexpr uint8_t MOST = CF | ZF | SF | OF;
    switch (code) {
        case M38 | 0xF2: flags(0, MOST, AF | PF); break;
        case M38 | 0xF3:
            i.kind = modrmReg & 7;
            if (i.kind < 1 || i.kind > 3) return;
            i.to = Operand::of(i.first);
            flags(0, MOST, AF | PF);
            break;
        case M38 | 0xF5: if (!prefix) flags(0, MOST, AF | PF); break;
        case M38 | 0xF6: break;
        case M38 | 0xF7: if (!prefix) flags(0, CF | ZF | OF, AF | PF | SF); break;
        case M3A | 0xF0: i.immediate = take<uint8_t>(); break;
        default: return;
    }
    const bool known = low == 0xF2 || low == 0xF3 ? prefix == 0 : low == 0xF5 ? prefix != P66 : low == 0xF6 || low == 0xF0 ? prefix == PF2 : true;
    if (known) i.op = Op::Bits;
}

// The prefix of AVX has the older ones in it, and one more register.
void Reader::vex(uint8_t start) {
    uint8_t last = take<uint8_t>();
    int table = 1;
    rex = 0x40 | (last & 0x80 ? 0 : 4);
    if (start == 0xC4) {
        rex |= (last & 0x40 ? 0 : 2) | (last & 0x20 ? 0 : 1);
        table = last & 31;
        last = take<uint8_t>();
        i.twice = last & 0x80;
        if (i.twice) rex |= 8;
    }
    if (!wide) rex = 0x40;
    narrow = (last & 3) == 1;
    i.repeat = (last & 3) == 2;
    i.repeatNot = (last & 3) == 3;
    i.first = int8_t(~last >> 3 & (wide ? 15 : 7));
    i.both = last & 4;
    const int prefix = (last & 3) << 8, low = take<uint8_t>();
    if (failed || table < 1 || table > 3) return;
    const int code = low | (table == 2 ? M38 : table == 3 ? M3A : 0);
    if ((table == 2 && low >= 0xF2 && low <= 0xF7) || (table == 3 && low == 0xF0)) return bits(code, prefix);
    if (code == 0x77) {
        i.op = prefix ? Op::Unknown : Op::Wide;
        i.code = 0x77;
        return;
    }
    if (code == 0xAE) {
        two(0xAE);
        if (i.kind != 2 && i.kind != 3) i.op = Op::Unknown;
        i.both = false;
        return;
    }
    const uint8_t* const operands = at;
    if (newer(code | prefix, i.both)) return;
    at = operands;
    i.op = Op::Unknown;
    if (!vector(code) || i.to.kind == Operand::Media || i.from.kind == Operand::Media) {
        i.op = Op::Unknown;
        return;
    }
    i.op = Op::Wide;
    // The same with one operand more, from a register, for which it has to be there twice.
    if (code >= 0x71 && code <= 0x73) {
        const int8_t to = i.first;
        i.first = i.to.reg;
        i.to = {Operand::Vector, to};
        i.from = {};
    } else if (alone(i.code) || ((low == 0x10 || low == 0x11) && (i.to.kind == Operand::Memory || i.from.kind == Operand::Memory))) {
        i.first = -1;
    }
    // Single numbers do not care which length is asked for.
    if ((prefix >= PF3 && ((low >= 0x51 && low <= 0x5F && low != 0x5B) || low == 0x10 || low == 0x11 || low == 0x2A || low == 0x2C || low == 0x2D || low == 0xC2)) ||
        low == 0x2E || low == 0x2F || code == (M3A | 0x0A) || code == (M3A | 0x0B)) i.both = false;
}

}  // namespace

Instruction decode(const uint8_t* code, size_t available, uint64_t pc, bool wide) {
    if (available > 15) available = 15;
    Reader r{code, code, code + available, wide, {}};
    r.i.pc = pc;
    for (;;) {
        const uint8_t byte = r.take<uint8_t>();
        if (r.failed) break;
        switch (byte) {
            case 0x66: r.narrow = true; r.rex = 0; continue;
            case 0x67: r.shortAddress = true; r.rex = 0; continue;
            case 0x26: case 0x2E: case 0x36: case 0x3E: r.rex = 0; continue;
            case 0x64: r.i.address.segment = 4; r.rex = 0; continue;
            case 0x65: r.i.address.segment = 5; r.rex = 0; continue;
            case 0xF0: r.i.lock = true; r.rex = 0; continue;
            case 0xF2: r.i.repeatNot = true; r.i.repeat = false; r.rex = 0; continue;
            case 0xF3: r.i.repeat = true; r.i.repeatNot = false; r.rex = 0; continue;
            default: break;
        }
        if (wide && (byte & 0xF0) == 0x40) {
            r.rex = byte;
            continue;
        }
        if (byte == 0x0F) {
            const uint8_t second = r.take<uint8_t>();
            if (!r.failed) r.two(second);
        } else if ((byte == 0xC4 || byte == 0xC5) && (wide || (r.at < r.end && *r.at >= 0xC0))) {
            r.vex(byte);
        } else if ((byte & 0xF0) == 0x70) {
            r.jump(Op::JumpIf, 1);
            r.condition(Op::JumpIf, byte & 15);
        } else {
            r.one(byte);
        }
        break;
    }
    if (r.failed) r.i.op = Op::Unknown;
    r.i.length = uint8_t(r.at - r.start);
    return r.i;
}

}  // namespace cpu
