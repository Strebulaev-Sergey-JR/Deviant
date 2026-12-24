#include "x86.h"

#include <cstring>

namespace cpu {

bool Instruction::endsBlock() const {
    switch (op) {
        case Op::Unknown: case Op::Jump: case Op::JumpTo: case Op::Call: case Op::CallTo: case Op::Return:
        case Op::Breakpoint: case Op::Interrupt: case Op::Syscall: case Op::Trap: return true;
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
            failed = true;
            return {};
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

    void one(uint8_t code);
    void two(uint8_t code);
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
            if (wide || shortAddress) return;  // a constant address of 64 bits is rare and not read yet
            i.op = Op::Mov;
            i.size = uint8_t(size);
            i.address.offset = take<int32_t>();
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

void Reader::two(uint8_t code) {
    const int size = code & 1 ? wordSize() : 1;
    switch (code) {
        case 0x05: i.op = wide ? Op::Syscall : Op::Unknown; return;
        case 0x0B: i.op = Op::Trap; return;
        case 0x0D: case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
            place(4);
            i.op = Op::Nop;
            return;
        case 0x31: i.op = Op::TimeStamp; return;
        case 0xA2: i.op = Op::CpuId; return;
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
            // Of these only the fences, which name a register, are known so far.
            if (there.kind == Operand::Register && (modrmReg & 7) >= 5) i.op = Op::Fence;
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
