// Reads x86 instructions: what each does, to what, and which flags it needs and sets.
#pragma once
#include <cstddef>
#include <cstdint>

namespace cpu {

enum Flag : uint8_t { CF = 1, PF = 2, AF = 4, ZF = 8, SF = 16, OF = 32, ALL_FLAGS = 63 };

enum class Op : uint8_t {
    Unknown, Alu, Test, Mov, MoveZero, MoveSign, Lea, Push, Pop, Inc, Dec, Not, Neg,
    Mul, ImulWide, Imul, Div, Idiv, Shift, ShiftDouble, BitTest, ScanForward, ScanReverse,
    TrailingZeros, LeadingZeros, CountBits, SwapBytes, Exchange, CompareExchange, CompareExchangePair,
    ExchangeAdd, MoveIf, SetIf, JumpIf, Jump, JumpTo, Call, CallTo, Return, Loop, JumpIfZeroCount,
    Widen, WidenPair, PushFlags, PopFlags, LoadAh, StoreAh, ClearCarry, SetCarry, FlipCarry,
    ClearDirection, SetDirection, Leave, PushAll, PopAll, MoveString, StoreString, LoadString,
    ScanString, CompareString, Nop, Fence, Breakpoint, Interrupt, Syscall, CpuId, TimeStamp, Trap, Translate,
    Vector, Float, RestoreFloat, CheckSum, SwapMove, Enter, Decimal, Wide, Bits, ControlRegister,
};

enum class AluOp : uint8_t { Add, Or, Adc, Sbb, And, Sub, Xor, Cmp };
enum class ShiftOp : uint8_t { Rol, Ror, Rcl, Rcr, Shl, Shr, Shl2, Sar };
enum class BitOp : uint8_t { Test, Set, Reset, Complement };

// The opcodes of vector instructions, with the prefix that chooses between their meanings and the
// table that they come from: 0F, 0F 38 or 0F 3A.
enum : uint16_t { P66 = 0x100, PF3 = 0x200, PF2 = 0x300, M38 = 0x400, M3A = 0x800 };

struct Operand {
    enum Kind : uint8_t { None, Register, High, Memory, Immediate, Vector, Media } kind = None;
    int8_t reg = 0;  // of High: the register whose second byte is meant

    static Operand of(int reg) { return {Register, int8_t(reg)}; }
};

struct Address {
    int8_t base = -1, index = -1;
    uint8_t scale = 0;    // a power of two
    int8_t segment = -1;  // 4 for FS and 5 for GS; the others start at zero
    bool relative = false;  // to the next instruction
    bool wide = false;      // computed in 64 bits
    bool small = false;     // computed in 16 bits, which only old code does
    int64_t offset = 0;
    bool operator==(const Address&) const = default;
};

struct Instruction {
    uint64_t pc = 0;
    uint64_t target = 0;  // of a jump that has a fixed one
    int64_t immediate = 0;
    Address address;
    Operand to, from;
    Op op = Op::Unknown;
    uint8_t length = 0;
    uint8_t size = 4;      // of the operands, in bytes
    uint8_t fromSize = 0;  // where it differs
    uint16_t code = 0;     // of vector instructions, and of the x87 unit with all three digits
    uint8_t kind = 0;      // an AluOp, ShiftOp, BitOp or condition
    bool lock = false, repeat = false, repeatNot = false;
    bool right = false;    // of the double shifts, the one to the right
    bool byCount = false;  // shifted by CL
    uint8_t reads = 0, writes = 0;
    uint8_t vague = 0;     // left in a state the manual does not define
    bool free = false;     // other threads need not see its loads and stores in order
    // Of AVX: one more register that is read, or none, one that chooses, both halves of 128 bits,
    // and the bit that mostly tells 64 from 32 bits.
    int8_t first = -1, mask = 0;
    bool both = false, twice = false;
    bool maybe = false;    // the flags may also stay as they were

    uint64_t next() const { return pc + length; }
    bool endsBlock() const;
};

// Reads one instruction. Op::Unknown stands for one that is not known, or not all there.
Instruction decode(const uint8_t* code, size_t available, uint64_t pc, bool wide);

// The flags a condition looks at.
uint8_t conditionReads(int condition);

}  // namespace cpu
