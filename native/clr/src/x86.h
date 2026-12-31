// The instructions of x86, as bytes, and the functions of helpers_x86.cpp.
#pragma once
#include "base.h"

namespace clr {

struct Object;
struct VTable;

namespace x86 {

// Numbers of registers. Of the 8-bit ones only al, cl, dl and bl can be named, by the same numbers.
enum : u8 { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI };
enum : u8 { XMM0, XMM1, XMM2 };
enum class Cc : u8 { O, NO, B, AE, E, NE, BE, A, S, NS, P, NP, L, GE, LE, G };
// The /digit of the groups of instructions, and for Alu also where its opcodes begin.
enum class Alu : u8 { Add, Or, Adc, Sbb, And, Sub, Xor, Cmp };
enum class Shift : u8 { Shl = 4, Shr = 5, Sar = 7 };
enum class Unary : u8 { Not = 2, Neg = 3, Mul = 4, Imul = 5, Div = 6, Idiv = 7 };  // with edx:eax but for the first two
enum class Sse : u8 { Sqrt = 0x51, Add = 0x58, Mul = 0x59, Sub = 0x5C, Div = 0x5E };

struct Mem {
    u8 base = EBP;
    i32 disp = 0;
    u8 index = ESP;          // ESP: none
    u8 scale = 0;            // the index is shifted left by this
};
inline Mem at(u8 base, i32 disp = 0) { return {base, disp, ESP, 0}; }

struct Asm {
    std::vector<u8> bytes;

    u32 here() const { return u32(bytes.size()); }
    void byte(u32 value) { bytes.push_back(u8(value)); }
    void word32(u32 value) { for (int n = 0; n < 4; n++) byte(value >> n * 8); }
    void patch32(u32 where, u32 value) { for (int n = 0; n < 4; n++) bytes[where + u32(n)] = u8(value >> n * 8); }

    // ---- Operands
    void registers(u8 reg, u8 rm) { byte(0xC0 | reg << 3 | rm); }
    void memory(u8 reg, const Mem& m) {
        const bool sib = m.index != ESP || m.base == ESP;
        const u8 mod = m.disp == 0 && m.base != EBP ? 0 : m.disp >= -128 && m.disp <= 127 ? 1 : 2;
        byte(u32(mod) << 6 | u32(reg) << 3 | (sib ? u32(ESP) : u32(m.base)));
        if (sib) byte(u32(m.scale) << 6 | u32(m.index) << 3 | m.base);
        if (mod == 1) byte(u32(m.disp));
        else if (mod == 2) word32(u32(m.disp));
    }
    // An address on its own: gives where its four bytes are.
    u32 absolute(u8 reg) {
        byte(u32(reg) << 3 | EBP);
        const u32 where = here();
        word32(0);
        return where;
    }

    // ---- Moves
    void mov(u8 to, u8 from) { byte(0x89); registers(from, to); }
    u32 movImm(u8 to, u32 value) { byte(0xB8 + to); const u32 where = here(); word32(value); return where; }
    void load(u8 to, const Mem& m) { byte(0x8B); memory(to, m); }
    void store(const Mem& m, u8 from) { byte(0x89); memory(from, m); }
    void storeImm(const Mem& m, u32 value) { byte(0xC7); memory(0, m); word32(value); }
    void store8(const Mem& m, u8 from) { byte(0x88); memory(from, m); }
    void store16(const Mem& m, u8 from) { byte(0x66); byte(0x89); memory(from, m); }
    void load8(u8 to, const Mem& m, bool isSigned) { byte(0x0F); byte(isSigned ? 0xBE : 0xB6); memory(to, m); }
    void load16(u8 to, const Mem& m, bool isSigned) { byte(0x0F); byte(isSigned ? 0xBF : 0xB7); memory(to, m); }
    void widen(u8 to, u8 from, bool halfword, bool isSigned) {
        byte(0x0F);
        byte((isSigned ? 0xBE : 0xB6) + (halfword ? 1 : 0));
        registers(to, from);
    }
    void lea(u8 to, const Mem& m) { byte(0x8D); memory(to, m); }

    // ---- Arithmetic
    void alu(Alu op, u8 to, u8 from) { byte(u32(op) * 8 + 1); registers(from, to); }
    void aluImm(Alu op, u8 to, i32 value) {
        const bool little = value >= -128 && value <= 127;
        byte(little ? 0x83 : 0x81);
        registers(u8(op), to);
        if (little) byte(u32(value));
        else word32(u32(value));
    }
    void test(u8 a, u8 b) { byte(0x85); registers(b, a); }
    void test8(u8 a, u8 b) { byte(0x84); registers(b, a); }
    void testByte(const Mem& m, u8 value) { byte(0xF6); memory(0, m); byte(value); }
    void testMem(const Mem& m, u8 reg) { byte(0x85); memory(reg, m); }
    void imul(u8 to, u8 from) { byte(0x0F); byte(0xAF); registers(to, from); }
    void unary(Unary op, u8 reg) { byte(0xF7); registers(u8(op), reg); }
    void cdq() { byte(0x99); }
    void shiftCl(Shift op, u8 reg) { byte(0xD3); registers(u8(op), reg); }
    void shiftImm(Shift op, u8 reg, u8 by) { byte(0xC1); registers(u8(op), reg); byte(by); }
    void shld(u8 to, u8 from) { byte(0x0F); byte(0xA5); registers(from, to); }  // by cl
    void shrd(u8 to, u8 from) { byte(0x0F); byte(0xAD); registers(from, to); }
    void testClImm(u8 value) { byte(0xF6); registers(0, ECX); byte(value); }
    void decMem(const Mem& m) { byte(0xFF); memory(1, m); }
    void set(Cc cc, u8 to) { byte(0x0F); byte(0x90 + u32(cc)); registers(0, to); }
    void and8(u8 to, u8 from) { byte(0x20); registers(from, to); }
    void or8(u8 to, u8 from) { byte(0x08); registers(from, to); }

    // ---- The stack and jumps. Those with a displacement give where it is.
    void push(u8 reg) { byte(0x50 + reg); }
    void pop(u8 reg) { byte(0x58 + reg); }
    void pushByte(u8 value) { byte(0x6A); byte(value); }
    void pushMem(const Mem& m) { byte(0xFF); memory(6, m); }
    void popMem(const Mem& m) { byte(0x8F); memory(0, m); }
    u32 jmp() { byte(0xE9); const u32 where = here(); word32(0); return where; }
    u32 jcc(Cc cc) { byte(0x0F); byte(0x80 + u32(cc)); const u32 where = here(); word32(0); return where; }
    u32 call() { byte(0xE8); const u32 where = here(); word32(0); return where; }
    void callReg(u8 reg) { byte(0xFF); registers(2, reg); }
    void jmpReg(u8 reg) { byte(0xFF); registers(4, reg); }
    void ret() { byte(0xC3); }
    void int3() { byte(0xCC); }

    // ---- Ordered between threads
    void xchg(const Mem& m, u8 reg, u32 size) {
        if (size == 2) byte(0x66);
        byte(size == 1 ? 0x86 : 0x87);
        memory(reg, m);
    }
    void xadd(const Mem& m, u8 reg, u32 size) {
        byte(0xF0);
        if (size == 2) byte(0x66);
        byte(0x0F);
        byte(size == 1 ? 0xC0 : 0xC1);
        memory(reg, m);
    }
    void cmpxchg(const Mem& m, u8 reg, u32 size) {
        byte(0xF0);
        if (size == 2) byte(0x66);
        byte(0x0F);
        byte(size == 1 ? 0xB0 : 0xB1);
        memory(reg, m);
    }
    void mfence() { byte(0x0F); byte(0xAE); byte(0xF0); }

    // ---- SSE2; `wide` is double
    void scalar(bool wide) { byte(wide ? 0xF2 : 0xF3); byte(0x0F); }
    void loadReal(bool wide, u8 to, const Mem& m) { scalar(wide); byte(0x10); memory(to, m); }
    void storeReal(bool wide, const Mem& m, u8 from) { scalar(wide); byte(0x11); memory(from, m); }
    void movq(u8 to, const Mem& m) { byte(0xF3); byte(0x0F); byte(0x7E); memory(to, m); }
    void movq(const Mem& m, u8 from) { byte(0x66); byte(0x0F); byte(0xD6); memory(from, m); }
    void movd(u8 to, u8 from) { byte(0x66); byte(0x0F); byte(0x6E); registers(to, from); }  // to xmm
    void real(Sse op, bool wide, u8 to, u8 from) { scalar(wide); byte(u32(op)); registers(to, from); }
    void intToReal(bool wide, u8 to, u8 from) { scalar(wide); byte(0x2A); registers(to, from); }
    void realToReal(bool toWide, u8 to, u8 from) { scalar(!toWide); byte(0x5A); registers(to, from); }
    void ucomi(bool wide, u8 a, u8 b) { if (wide) byte(0x66); byte(0x0F); byte(0x2E); registers(a, b); }

    // ---- x87, for what cdecl wants in st0 and for numbers of 64 bits
    void fld(bool wide, const Mem& m) { byte(wide ? 0xDD : 0xD9); memory(0, m); }
    void fstp(bool wide, const Mem& m) { byte(wide ? 0xDD : 0xD9); memory(3, m); }
    void fild64(const Mem& m) { byte(0xDF); memory(5, m); }
};

} // namespace x86

// What compiled x86 code calls for operations that are not worth writing out. All are cdecl.
namespace x86help {

i64 divide(i64 a, i64 b);                 // the caller has looked for zero; by -1 nothing overflows
i64 rest(i64 a, i64 b);
u64 divideU(u64 a, u64 b);
u64 restU(u64 a, u64 b);
i64 mulHigh(i64 a, i64 b);
i64 mulOvf(i64 a, i64 b);                 // these two raise OverflowException
u64 mulOvfU(u64 a, u64 b);
// From real numbers: what does not fit goes to the nearest end, what is no number to zero.
i32 toInt(double value);
u32 toUInt(double value);
i64 toLong(double value);
u64 toULong(double value);
double fromULong(u64 value);
float fromULongF(u64 value);
double floorD(double value);
double ceilD(double value);
double truncD(double value);
double roundD(double value);              // half to even
float floorF(float value);
float ceilF(float value);
float truncF(float value);
float roundF(float value);
double minD(double a, double b);          // as on ARM64: no number wins, and -0 is below 0
double maxD(double a, double b);
float minF(float a, float b);
float maxF(float a, float b);
double fmaD(double a, double b, double c);
float fmaF(float a, float b, float c);
i64 exchange(i64* at, i64 value);         // all three give what was there
i64 add(i64* at, i64 value);
i64 compareExchange(i64* at, i64 value, i64 comparand);
Object* allocate(VTable* table);

} // namespace x86help
} // namespace clr
