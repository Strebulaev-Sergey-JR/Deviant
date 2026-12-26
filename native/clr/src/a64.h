// The instructions of the processor, as numbers.
#pragma once
#include "base.h"

namespace clr {

enum : u8 { ZR = 31, SP = 31, FP = 29, LR = 30, X16 = 16, X17 = 17 };
enum class Cc : u8 { Eq, Ne, Hs, Lo, Mi, Pl, Vs, Vc, Hi, Ls, Ge, Lt, Gt, Le, Al };
inline Cc inverse(Cc cc) { return Cc(u8(cc) ^ 1); }

// Whether a number can be written into and, orr and eor: a run of ones, turned and repeated.
inline bool bitPattern(u64 value, bool wide, u32& field) {
    if (!wide) value = (value & 0xFFFFFFFF) | value << 32;
    if (value == 0 || value == ~0ull) return false;
    u32 size = 64;
    while (size > 2) {
        const u32 half = size / 2;
        const u64 mask = (1ull << half) - 1;
        if ((value & mask) != (value >> half & mask)) break;
        size = half;
    }
    const u64 mask = size == 64 ? ~0ull : (1ull << size) - 1;
    const u64 one = value & mask;
    for (u32 turn = 0; turn < size; turn++) {
        const u64 back = turn ? ((one << turn | one >> (size - turn)) & mask) : one;
        if (back & (back + 1)) continue;
        const u32 ones = u32(__builtin_popcountll(back));
        field = (size == 64 ? 1u << 12 : 0) | turn << 6 | (((~(size * 2 - 1)) & 0x3F) | (ones - 1));
        return true;
    }
    return false;
}
inline bool fitsAdd(i64 value) { const u64 v = value < 0 ? 0 - u64(value) : u64(value); return v < 0x1000 || (!(v & 0xFFF) && v < 0x1000000); }
// The reals that fit into the instruction itself.
inline bool smallReal(u64 bits, bool wide, u32& field) {
    double value;
    if (wide) memcpy(&value, &bits, 8);
    else { const u32 low = u32(bits); float f; memcpy(&f, &low, 4); value = double(f); }
    u64 b;
    memcpy(&b, &value, 8);
    if (b & 0xFFFFFFFFFFFFull) return false;
    const u32 exponent = u32(b >> 54 & 0x1FF);
    if (exponent != 0x100 && exponent != 0x0FF) return false;
    field = u32(b >> 63) << 7 | (exponent == 0x0FF ? 1u : 0u) << 6 | u32(b >> 48 & 0x3F);
    return true;
}

struct Asm {
    std::vector<u32> words;
    u32 here() const { return u32(words.size() * 4); }
    void put(u32 word) { words.push_back(word); }
    static u32 w(bool wide) { return wide ? 1u << 31 : 0; }

    // ---- Whole numbers
    void addReg(bool wide, u8 d, u8 n, u8 m, u32 shift = 0) { put(0x0B000000 | w(wide) | u32(m) << 16 | shift << 10 | u32(n) << 5 | d); }
    void subReg(bool wide, u8 d, u8 n, u8 m, u32 shift = 0) { put(0x4B000000 | w(wide) | u32(m) << 16 | shift << 10 | u32(n) << 5 | d); }
    void addsReg(bool wide, u8 d, u8 n, u8 m) { put(0x2B000000 | w(wide) | u32(m) << 16 | u32(n) << 5 | d); }
    void subsReg(bool wide, u8 d, u8 n, u8 m) { put(0x6B000000 | w(wide) | u32(m) << 16 | u32(n) << 5 | d); }
    // The second one a 32-bit number made wide, shifted by up to 4.
    void addExtended(u8 d, u8 n, u8 m, bool isSigned, u32 shift) { put(0x8B200000 | u32(m) << 16 | (isSigned ? 6u : 2u) << 13 | shift << 10 | u32(n) << 5 | d); }
    void addImm(bool wide, u8 d, u8 n, i64 by) {
        const bool less = by < 0;
        const u64 v = less ? 0 - u64(by) : u64(by);
        const bool high = v >= 0x1000;
        put((less ? 0x51000000 : 0x11000000) | w(wide) | (high ? 1u << 22 : 0) | u32(high ? v >> 12 : v) << 10 | u32(n) << 5 | d);
    }
    void addsImm(bool wide, u8 d, u8 n, i64 by) {
        const bool less = by < 0;
        const u64 v = less ? 0 - u64(by) : u64(by);
        const bool high = v >= 0x1000;
        put((less ? 0x71000000 : 0x31000000) | w(wide) | (high ? 1u << 22 : 0) | u32(high ? v >> 12 : v) << 10 | u32(n) << 5 | d);
    }
    void cmpImm(bool wide, u8 n, i64 value) {
        // Compared with a negative one by adding.
        const bool less = value < 0;
        const u64 v = less ? 0 - u64(value) : u64(value);
        const bool high = v >= 0x1000;
        put((less ? 0x31000000 : 0x71000000) | w(wide) | (high ? 1u << 22 : 0) | u32(high ? v >> 12 : v) << 10 | u32(n) << 5 | ZR);
    }
    void cmpReg(bool wide, u8 n, u8 m) { subsReg(wide, ZR, n, m); }
    enum Logic : u32 { AND = 0x0A000000, ORR = 0x2A000000, EOR = 0x4A000000, ANDS = 0x6A000000 };
    void logicReg(Logic op, bool wide, u8 d, u8 n, u8 m, u32 shift = 0) { put(op | w(wide) | u32(m) << 16 | shift << 10 | u32(n) << 5 | d); }
    void logicImm(Logic op, bool wide, u8 d, u8 n, u32 field) { put((op ^ 0x18000000) | w(wide) | field << 10 | u32(n) << 5 | d); }
    void notReg(bool wide, u8 d, u8 m) { put(0x2A200000 | w(wide) | u32(m) << 16 | u32(ZR) << 5 | d); }
    void movReg(bool wide, u8 d, u8 m) { logicReg(ORR, wide, d, ZR, m); }
    void movSp(u8 d, u8 n) { addImm(true, d, n, 0); }
    void movz(bool wide, u8 d, u16 value, u32 half = 0) { put(0x52800000 | w(wide) | half << 21 | u32(value) << 5 | d); }
    void movn(bool wide, u8 d, u16 value, u32 half = 0) { put(0x12800000 | w(wide) | half << 21 | u32(value) << 5 | d); }
    void movk(bool wide, u8 d, u16 value, u32 half) { put(0x72800000 | w(wide) | half << 21 | u32(value) << 5 | d); }
    void mov(bool wide, u8 d, u64 value) {
        if (!wide) value &= 0xFFFFFFFF;
        const u32 halves = wide ? 4 : 2;
        u32 zeroes = 0, ones = 0, field;
        for (u32 n = 0; n < halves; n++) {
            const u16 part = u16(value >> n * 16);
            zeroes += part == 0;
            ones += part == 0xFFFF;
        }
        if (zeroes < halves - 1 && ones < halves - 1 && bitPattern(value, wide, field)) return logicImm(ORR, wide, d, ZR, field);
        const bool inverted = ones > zeroes;
        bool first = true;
        for (u32 n = 0; n < halves; n++) {
            const u16 part = u16(value >> n * 16);
            if (part == (inverted ? 0xFFFF : 0)) continue;
            if (first) inverted ? movn(wide, d, u16(~part), n) : movz(wide, d, part, n);
            else movk(wide, d, part, n);
            first = false;
        }
        if (first) inverted ? movn(wide, d, 0) : movz(wide, d, 0);
    }
    void madd(bool wide, u8 d, u8 n, u8 m, u8 a) { put(0x1B000000 | w(wide) | u32(m) << 16 | u32(a) << 10 | u32(n) << 5 | d); }
    void msub(bool wide, u8 d, u8 n, u8 m, u8 a) { put(0x1B008000 | w(wide) | u32(m) << 16 | u32(a) << 10 | u32(n) << 5 | d); }
    void mul(bool wide, u8 d, u8 n, u8 m) { madd(wide, d, n, m, ZR); }
    void smull(u8 d, u8 n, u8 m) { put(0x9B207C00 | u32(m) << 16 | u32(n) << 5 | d); }
    void umull(u8 d, u8 n, u8 m) { put(0x9BA07C00 | u32(m) << 16 | u32(n) << 5 | d); }
    void smulh(u8 d, u8 n, u8 m) { put(0x9B407C00 | u32(m) << 16 | u32(n) << 5 | d); }
    void umulh(u8 d, u8 n, u8 m) { put(0x9BC07C00 | u32(m) << 16 | u32(n) << 5 | d); }
    void divide(bool wide, bool isSigned, u8 d, u8 n, u8 m) { put(0x1AC00800 | w(wide) | (isSigned ? 0x400 : 0) | u32(m) << 16 | u32(n) << 5 | d); }
    enum Turn : u32 { LSL = 0x2000, LSR = 0x2400, ASR = 0x2800 };
    void shiftReg(Turn op, bool wide, u8 d, u8 n, u8 m) { put(0x1AC00000 | op | w(wide) | u32(m) << 16 | u32(n) << 5 | d); }
    void bits(bool isSigned, bool wide, u8 d, u8 n, u32 from, u32 to) {
        put((isSigned ? 0x13000000 : 0x53000000) | (wide ? 0x80400000 : 0) | from << 16 | to << 10 | u32(n) << 5 | d);
    }
    void shiftImm(Turn op, bool wide, u8 d, u8 n, u32 by) {
        const u32 size = wide ? 64 : 32;
        by &= size - 1;
        if (op == LSL) bits(false, wide, d, n, (size - by) & (size - 1), size - 1 - by);
        else bits(op == ASR, wide, d, n, by, size - 1);
    }
    void select(bool wide, u8 d, u8 n, u8 m, Cc cc) { put(0x1A800000 | w(wide) | u32(m) << 16 | u32(cc) << 12 | u32(n) << 5 | d); }
    void set(u8 d, Cc cc) { put(0x1A9F07E0 | u32(inverse(cc)) << 12 | d); }

    // ---- Memory. size: 0 to 3 for 1 to 8 bytes; the ways to load follow the processor's opc.
    enum Way : u32 { STORE = 0, LOAD = 1, LOAD_SIGNED_64 = 2, LOAD_SIGNED_32 = 3 };
    static bool fitsScaled(u32 size, i64 at) { return at >= 0 && !(at & ((1 << size) - 1)) && at >> size < 0x1000; }
    static bool fitsAny(u32 size, i64 at) { return fitsScaled(size, at) || (at >= -256 && at < 256); }
    void memory(u32 size, Way way, u8 t, u8 n, i64 at, bool real = false) {
        const u32 base = size << 30 | (real ? 1u << 26 : 0) | u32(way) << 22 | u32(n) << 5 | t;
        if (fitsScaled(size, at)) put(0x39000000 | base | u32(at >> size) << 10);
        else put(0x38000000 | base | (u32(at) & 0x1FF) << 12);
    }
    // How the index is meant: 3 whole, 2 a 32-bit one, 6 a signed 32-bit one.
    void memoryIndexed(u32 size, Way way, u8 t, u8 n, u8 m, u32 meaning, bool scaled, bool real = false) {
        put(0x38200800 | size << 30 | (real ? 1u << 26 : 0) | u32(way) << 22 | u32(m) << 16 | meaning << 13 | (scaled ? 1u << 12 : 0) | u32(n) << 5 | t);
    }
    void ldr(u8 t, u8 n, i64 at = 0) { memory(3, LOAD, t, n, at); }
    void str(u8 t, u8 n, i64 at = 0) { memory(3, STORE, t, n, at); }
    void ldr32(u8 t, u8 n, i64 at = 0) { memory(2, LOAD, t, n, at); }
    void str32(u8 t, u8 n, i64 at = 0) { memory(2, STORE, t, n, at); }
    void ldrLiteral(u8 t, i32 by) { put(0x58000000 | (u32(by / 4) & 0x7FFFF) << 5 | t); }
    enum Pair : u32 { OFFSET = 2, BEFORE = 3, AFTER = 1 };
    void pair(bool load, u8 a, u8 b, u8 n, i32 at, Pair way = OFFSET, bool real = false) {
        put((real ? 0x6C000000 : 0xA8000000) | u32(way) << 23 | (load ? 1u << 22 : 0) | (u32(at / 8) & 0x7F) << 15 | u32(b) << 10 | u32(n) << 5 | a);
    }
    void stp(u8 a, u8 b, u8 n, i32 at, Pair way = OFFSET) { pair(false, a, b, n, at, way); }
    void ldp(u8 a, u8 b, u8 n, i32 at, Pair way = OFFSET) { pair(true, a, b, n, at, way); }
    // In order among the others.
    void ldar(u32 size, u8 t, u8 n) { put(0x08DFFC00 | size << 30 | u32(n) << 5 | t); }
    void stlr(u32 size, u8 t, u8 n) { put(0x089FFC00 | size << 30 | u32(n) << 5 | t); }
    void ldaxr(u32 size, u8 t, u8 n) { put(0x085FFC00 | size << 30 | u32(n) << 5 | t); }
    void stlxr(u32 size, u8 s, u8 t, u8 n) { put(0x0800FC00 | size << 30 | u32(s) << 16 | u32(n) << 5 | t); }
    void dmb() { put(0xD5033BBF); }

    // ---- Going elsewhere; places are told as bytes from here.
    void b(i32 by) { put(0x14000000 | (u32(by >> 2) & 0x3FFFFFF)); }
    void bl(i32 by) { put(0x94000000 | (u32(by >> 2) & 0x3FFFFFF)); }
    void bcc(Cc cc, i32 by) { put(0x54000000 | (u32(by >> 2) & 0x7FFFF) << 5 | u32(cc)); }
    void cbz(bool wide, bool nonzero, u8 t, i32 by) { put(0x34000000 | w(wide) | (nonzero ? 1u << 24 : 0) | (u32(by >> 2) & 0x7FFFF) << 5 | t); }
    void br(u8 n) { put(0xD61F0000 | u32(n) << 5); }
    void blr(u8 n) { put(0xD63F0000 | u32(n) << 5); }
    void ret(u8 n = LR) { put(0xD65F0000 | u32(n) << 5); }
    void adr(u8 d, i32 by) { put(0x10000000 | (u32(by) & 3) << 29 | (u32(by >> 2) & 0x7FFFF) << 5 | d); }
    void adrp(u8 d, i32 pages) { put(0x90000000 | (u32(pages) & 3) << 29 | (u32(pages >> 2) & 0x7FFFF) << 5 | d); }
    void brk(u16 number) { put(0xD4200000 | u32(number) << 5); }

    // ---- Reals
    static u32 t(bool wide) { return wide ? 1u << 22 : 0; }
    enum Real2 : u32 { FADD = 0x1E202800, FSUB = 0x1E203800, FMUL = 0x1E200800, FDIV = 0x1E201800, FMAX = 0x1E204800, FMIN = 0x1E205800 };
    void real2(Real2 op, bool wide, u8 d, u8 n, u8 m) { put(op | t(wide) | u32(m) << 16 | u32(n) << 5 | d); }
    enum Real1 : u32 { FMOV = 0x1E204000, FABS = 0x1E20C000, FNEG = 0x1E214000, FSQRT = 0x1E21C000, FRINTN = 0x1E244000, FRINTP = 0x1E24C000, FRINTM = 0x1E254000, FRINTZ = 0x1E25C000 };
    void real1(Real1 op, bool wide, u8 d, u8 n) { put(op | t(wide) | u32(n) << 5 | d); }
    void fcvt(bool toWide, u8 d, u8 n) { put((toWide ? 0x1E22C000 : 0x1E624000) | u32(n) << 5 | d); }
    void fcmp(bool wide, u8 n, u8 m) { put(0x1E202000 | t(wide) | u32(m) << 16 | u32(n) << 5); }
    void fcmpZero(bool wide, u8 n) { put(0x1E202008 | t(wide) | u32(n) << 5); }
    void fcsel(bool wide, u8 d, u8 n, u8 m, Cc cc) { put(0x1E200C00 | t(wide) | u32(m) << 16 | u32(cc) << 12 | u32(n) << 5 | d); }
    void toReal(bool isSigned, bool wideReal, bool wideInt, u8 d, u8 n) { put((isSigned ? 0x1E220000 : 0x1E230000) | t(wideReal) | w(wideInt) | u32(n) << 5 | d); }
    void toInt(bool isSigned, bool wideReal, bool wideInt, u8 d, u8 n) { put((isSigned ? 0x1E380000 : 0x1E390000) | t(wideReal) | w(wideInt) | u32(n) << 5 | d); }
    void bitsToReal(bool wide, u8 d, u8 n) { put((wide ? 0x9E670000 : 0x1E270000) | u32(n) << 5 | d); }
    void bitsToInt(bool wide, u8 d, u8 n) { put((wide ? 0x9E660000 : 0x1E260000) | u32(n) << 5 | d); }
    void fmovImm(bool wide, u8 d, u32 field) { put(0x1E201000 | t(wide) | field << 13 | d); }
};

} // namespace clr
