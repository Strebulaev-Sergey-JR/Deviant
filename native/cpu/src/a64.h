// Writes ARMv8.0 instructions into memory. Nothing newer is used unless its name says so.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

namespace cpu {

using Reg = int;
constexpr Reg ZR = 31;

enum Cond : uint8_t { EQ, NE, HS, LO, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL };
constexpr Cond opposite(Cond c) { return Cond(c ^ 1); }

enum Shift : uint8_t { LSL, LSR, ASR, ROR };

// A place in the code that is jumped to before or after it is known.
struct Label {
    uint32_t* at = nullptr;
    int last = -1;  // of those that lead here and are not finished yet: see Assembler::uses
    int count = 0;  // how many of these there are
};

struct Families {
    // Vectors. The words of whole families of instructions are put together here; `log` is the size
    // of the numbers in them, and for fractions `wide` chooses between 64 and 32 bits.
    static constexpr uint32_t FULL = 1u << 30;
    static constexpr uint32_t same(int u, int log, uint32_t op) { return 0x4E200400u | uint32_t(u) << 29 | uint32_t(log) << 22 | op << 11; }
    static constexpr uint32_t misc(int u, int log, uint32_t op) { return 0x4E200800u | uint32_t(u) << 29 | uint32_t(log) << 22 | op << 12; }
    static constexpr uint32_t mix(int log, uint32_t op) { return 0x4E000800u | uint32_t(log) << 22 | op << 12; }
    static constexpr uint32_t longer(int u, int log, uint32_t op) { return 0x0E200000u | uint32_t(u) << 29 | uint32_t(log) << 22 | op << 12; }
    enum : uint32_t { ZIP1 = 3, ZIP2 = 7, UZP1 = 1, UZP2 = 5, TRN1 = 2, TRN2 = 6 };
};
struct Words : Families {
    static constexpr uint32_t AND = same(0, 0, 3), BIC = same(0, 1, 3), ORR = same(0, 2, 3), ORN = same(0, 3, 3);
    // One round of AES each, of which the first two also add a key before that. For v2.
    static constexpr uint32_t AES_FORTH = 0x4E284800, AES_BACK = 0x4E285800, AES_MIX = 0x4E286800, AES_UNMIX = 0x4E287800;
    static constexpr uint32_t MULTIPLY_BITS = 0x0EE0E000;  // the lower halves, without carries, for v3
    static constexpr uint32_t EOR = same(1, 0, 3), BSL = same(1, 1, 3), BIT = same(1, 2, 3), BIF = same(1, 3, 3);
};

struct Assembler : Words {
    uint32_t* code = nullptr;  // where the next instruction goes
    uint32_t* limit = nullptr;
    bool full = false;
    struct Use {
        uint32_t* at;
        int before;  // the one before it that leads to the same label
    };
    std::vector<Use> uses;

    void put(uint32_t word) {
        if (code < limit) *code++ = word;
        else full = true;
    }

    // Arithmetic. `x` chooses between 64 and 32 bits everywhere.
    void addSubImm(bool x, bool sub, bool flags, Reg d, Reg n, uint32_t imm12, bool shifted = false) {
        put(0x11000000u | sf(x) | uint32_t(sub) << 30 | uint32_t(flags) << 29 | uint32_t(shifted) << 22 | imm12 << 10 | rn(n) | d);
    }
    void addSub(bool x, bool sub, bool flags, Reg d, Reg n, Reg m, Shift shift = LSL, int by = 0) {
        put(0x0B000000u | sf(x) | uint32_t(sub) << 30 | uint32_t(flags) << 29 | uint32_t(shift) << 22 | rm(m) | uint32_t(by) << 10 | rn(n) | d);
    }
    void add(bool x, Reg d, Reg n, Reg m, Shift shift = LSL, int by = 0) { addSub(x, false, false, d, n, m, shift, by); }
    void sub(bool x, Reg d, Reg n, Reg m, Shift shift = LSL, int by = 0) { addSub(x, true, false, d, n, m, shift, by); }
    void cmp(bool x, Reg n, Reg m) { addSub(x, true, true, ZR, n, m); }
    void cmpImm(bool x, Reg n, uint32_t imm12) { addSubImm(x, true, true, ZR, n, imm12); }
    // Compares with the sign-extended low part of a register: 0 byte, 1 half, 2 word.
    void cmpSigned(bool x, Reg n, Reg m, int part) { put(0x6B20801Fu | sf(x) | rm(m) | uint32_t(part) << 13 | rn(n)); }
    // The same with nothing above that part: 0 byte, 1 half.
    void cmpPart(Reg n, Reg m, int part) { put(0x6B20001Fu | rm(m) | uint32_t(part) << 13 | rn(n)); }
    void adcSbc(bool x, bool sbc, bool flags, Reg d, Reg n, Reg m) {
        put(0x1A000000u | sf(x) | uint32_t(sbc) << 30 | uint32_t(flags) << 29 | rm(m) | rn(n) | d);
    }

    // Logic. opc: 0 and, 1 or, 2 exclusive or, 3 and with flags.
    void logic(bool x, int opc, Reg d, Reg n, Reg m, Shift shift = LSL, int by = 0, bool invert = false) {
        put(0x0A000000u | sf(x) | uint32_t(opc) << 29 | uint32_t(shift) << 22 | uint32_t(invert) << 21 | rm(m) | uint32_t(by) << 10 | rn(n) | d);
    }
    void and_(bool x, Reg d, Reg n, Reg m) { logic(x, 0, d, n, m); }
    void orr(bool x, Reg d, Reg n, Reg m, Shift shift = LSL, int by = 0) { logic(x, 1, d, n, m, shift, by); }
    void eor(bool x, Reg d, Reg n, Reg m, Shift shift = LSL, int by = 0) { logic(x, 2, d, n, m, shift, by); }
    void mvn(bool x, Reg d, Reg m) { logic(x, 1, d, ZR, m, LSL, 0, true); }
    void mov(bool x, Reg d, Reg m) { orr(x, d, ZR, m); }

    // Not every constant can be written into a logic instruction: false if this one cannot.
    bool logicImm(bool x, int opc, Reg d, Reg n, uint64_t imm) {
        uint32_t bits;
        if (!bitmask(x, imm, bits)) return false;
        put(0x12000000u | sf(x) | uint32_t(opc) << 29 | bits << 10 | rn(n) | d);
        return true;
    }

    // The page of an address, if it is within 4 GB of this place in the code. Code runs where it is written.
    bool adrp(Reg d, uint64_t address) {
        const int64_t pages = int64_t(address >> 12) - int64_t(uint64_t(code) >> 12);
        if (pages < -(1 << 20) || pages >= 1 << 20) return false;
        put(0x90000000u | (uint32_t(pages) & 3) << 29 | (uint32_t(pages) >> 2 & 0x7FFFF) << 5 | uint32_t(d));
        return true;
    }

    void movImm(Reg d, uint64_t value) {
        const bool x = value >> 32;
        const int parts = x ? 4 : 2;
        int zeros = 0, ones = 0;
        for (int i = 0; i < parts; i++) {
            const uint16_t part = uint16_t(value >> 16 * i);
            zeros += part == 0;
            ones += part == 0xFFFF;
        }
        uint32_t bits;
        if (zeros < parts - 1 && ones < parts - 1 && bitmask(x, value, bits)) {
            put(0x12000000u | sf(x) | 1u << 29 | bits << 10 | rn(ZR) | d);
            return;
        }
        const bool inverted = ones > zeros;
        const uint16_t common = inverted ? 0xFFFF : 0;
        // Addresses in libraries mostly have three parts, and lie near the translated code.
        const uint32_t rest = uint32_t(value & 0xFFF);
        if (x && parts - (inverted ? ones : zeros) > 1 + (rest != 0) && adrp(d, value)) {
            if (rest) addSubImm(true, false, false, d, d, rest);
            return;
        }
        bool first = true;
        for (int i = 0; i < parts; i++) {
            const uint16_t part = uint16_t(value >> 16 * i);
            if (part == common && !(first && i == parts - 1)) continue;
            const uint32_t place = uint32_t(i) << 21;
            if (!first) put(0x72800000u | sf(x) | place | uint32_t(part) << 5 | d);
            else if (inverted) put(0x12800000u | sf(x) | place | uint32_t(uint16_t(~part)) << 5 | d);
            else put(0x52800000u | sf(x) | place | uint32_t(part) << 5 | d);
            first = false;
        }
    }

    // Fields of bits.
    void ubfm(bool x, Reg d, Reg n, int r, int s) { put(0x53000000u | sf(x) | uint32_t(x) << 22 | uint32_t(r) << 16 | uint32_t(s) << 10 | rn(n) | d); }
    void sbfm(bool x, Reg d, Reg n, int r, int s) { put(0x13000000u | sf(x) | uint32_t(x) << 22 | uint32_t(r) << 16 | uint32_t(s) << 10 | rn(n) | d); }
    void bfm(bool x, Reg d, Reg n, int r, int s) { put(0x33000000u | sf(x) | uint32_t(x) << 22 | uint32_t(r) << 16 | uint32_t(s) << 10 | rn(n) | d); }
    void lsl(bool x, Reg d, Reg n, int by) { const int w = x ? 64 : 32; ubfm(x, d, n, (w - by) % w, w - 1 - by); }
    void lsr(bool x, Reg d, Reg n, int by) { ubfm(x, d, n, by, x ? 63 : 31); }
    void asr(bool x, Reg d, Reg n, int by) { sbfm(x, d, n, by, x ? 63 : 31); }
    void ubfx(bool x, Reg d, Reg n, int low, int width) { ubfm(x, d, n, low, low + width - 1); }
    void sbfx(bool x, Reg d, Reg n, int low, int width) { sbfm(x, d, n, low, low + width - 1); }
    void bfi(bool x, Reg d, Reg n, int low, int width) { const int w = x ? 64 : 32; bfm(x, d, n, (w - low) % w, width - 1); }
    void bfxil(bool x, Reg d, Reg n, int low, int width) { bfm(x, d, n, low, low + width - 1); }
    void extr(bool x, Reg d, Reg n, Reg m, int low) { put(0x13800000u | sf(x) | uint32_t(x) << 22 | rm(m) | uint32_t(low) << 10 | rn(n) | d); }

    void shiftBy(bool x, Shift kind, Reg d, Reg n, Reg m) { put(0x1AC02000u | sf(x) | rm(m) | uint32_t(kind) << 10 | rn(n) | d); }
    void divide(bool x, bool isSigned, Reg d, Reg n, Reg m) { put(0x1AC00800u | sf(x) | rm(m) | uint32_t(isSigned) << 10 | rn(n) | d); }
    void rbit(bool x, Reg d, Reg n) { put(0x5AC00000u | sf(x) | rn(n) | d); }
    void rev(bool x, Reg d, Reg n) { put((x ? 0xDAC00C00u : 0x5AC00800u) | rn(n) | d); }
    void clz(bool x, Reg d, Reg n) { put(0x5AC01000u | sf(x) | rn(n) | d); }
    void madd(bool x, Reg d, Reg n, Reg m, Reg a) { put(0x1B000000u | sf(x) | rm(m) | uint32_t(a) << 10 | rn(n) | d); }
    void msub(bool x, Reg d, Reg n, Reg m, Reg a) { put(0x1B008000u | sf(x) | rm(m) | uint32_t(a) << 10 | rn(n) | d); }
    void mul(bool x, Reg d, Reg n, Reg m) { madd(x, d, n, m, ZR); }
    void mulLong(bool isSigned, Reg d, Reg n, Reg m) { put((isSigned ? 0x9B207C00u : 0x9BA07C00u) | rm(m) | rn(n) | d); }
    void mulHigh(bool isSigned, Reg d, Reg n, Reg m) { put((isSigned ? 0x9B407C00u : 0x9BC07C00u) | rm(m) | rn(n) | d); }

    // Choices.
    void csel(bool x, Reg d, Reg n, Reg m, Cond c) { put(0x1A800000u | sf(x) | rm(m) | uint32_t(c) << 12 | rn(n) | d); }
    void cset(Reg d, Cond c) { put(0x1A9F07E0u | uint32_t(opposite(c)) << 12 | d); }
    // Compares only where the condition holds, and otherwise sets the flags to what is given.
    void ccmp(bool x, Reg n, Reg m, int otherwise, Cond c) { put(0x7A400000u | sf(x) | rm(m) | uint32_t(c) << 12 | rn(n) | otherwise); }
    void readFlags(Reg d) { put(0xD53B4200u | d); }
    void writeFlags(Reg n) { put(0xD51B4200u | n); }

    // Memory. `log` is the size as a power of two.
    static bool offsetFits(int64_t offset, int log) {
        return (offset >= 0 && (offset & ((1 << log) - 1)) == 0 && offset >> log < 4096) || (offset >= -256 && offset < 256);
    }
    void memory(uint32_t scaled, uint32_t unscaled, Reg t, Reg n, int64_t offset, int log) {
        if (offset >= 0 && (offset & ((1 << log) - 1)) == 0 && offset >> log < 4096) put(scaled | uint32_t(offset >> log) << 10 | rn(n) | t);
        else put(unscaled | (uint32_t(offset) & 0x1FF) << 12 | rn(n) | t);
    }
    void ldr(int log, Reg t, Reg n, int64_t offset = 0) { memory(0x39400000u | uint32_t(log) << 30, 0x38400000u | uint32_t(log) << 30, t, n, offset, log); }
    void str(int log, Reg t, Reg n, int64_t offset = 0) { memory(0x39000000u | uint32_t(log) << 30, 0x38000000u | uint32_t(log) << 30, t, n, offset, log); }
    // Extends the sign to 64 or 32 bits.
    void ldrs(bool x, int log, Reg t, Reg n, int64_t offset = 0) {
        if (!x && log == 2) return ldr(log, t, n, offset);
        const uint32_t kind = uint32_t(log) << 30 | (x ? 0u : 1u << 22);
        memory(0x39800000u | kind, 0x38800000u | kind, t, n, offset, log);
    }
    void ldrQ(Reg t, Reg n, int64_t offset = 0) { memory(0x3DC00000u, 0x3CC00000u, t, n, offset, 4); }
    void strQ(Reg t, Reg n, int64_t offset = 0) { memory(0x3D800000u, 0x3C800000u, t, n, offset, 4); }
    void ldrPost(int log, Reg t, Reg n, int step) { put(0x38400400u | uint32_t(log) << 30 | (uint32_t(step) & 0x1FF) << 12 | rn(n) | t); }
    void strPost(int log, Reg t, Reg n, int step) { put(0x38000400u | uint32_t(log) << 30 | (uint32_t(step) & 0x1FF) << 12 | rn(n) | t); }
    void strPre(int log, Reg t, Reg n, int step) { put(0x38000C00u | uint32_t(log) << 30 | (uint32_t(step) & 0x1FF) << 12 | rn(n) | t); }
    void ldp(Reg a, Reg b, Reg n, int offset) { put(0xA9400000u | (uint32_t(offset / 8) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }
    void stp(Reg a, Reg b, Reg n, int offset) { put(0xA9000000u | (uint32_t(offset / 8) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }
    void ldpPost(Reg a, Reg b, Reg n, int step) { put(0xA8C00000u | (uint32_t(step / 8) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }
    void stpPre(Reg a, Reg b, Reg n, int step) { put(0xA9800000u | (uint32_t(step / 8) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }
    void ldpQ(Reg a, Reg b, Reg n, int offset) { put(0xAD400000u | (uint32_t(offset / 16) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }
    void stpQ(Reg a, Reg b, Reg n, int offset) { put(0xAD000000u | (uint32_t(offset / 16) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }
    void ldpD(Reg a, Reg b, Reg n, int offset) { put(0x6D400000u | (uint32_t(offset / 8) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }
    void stpD(Reg a, Reg b, Reg n, int offset) { put(0x6D000000u | (uint32_t(offset / 8) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }

    // Memory that other threads change at the same time.
    void ldxr(int log, Reg t, Reg n) { put(0x085F7C00u | uint32_t(log) << 30 | rn(n) | t); }
    void ldaxr(int log, Reg t, Reg n) { put(0x085FFC00u | uint32_t(log) << 30 | rn(n) | t); }
    void stlxr(int log, Reg failed, Reg t, Reg n) { put(0x0800FC00u | uint32_t(log) << 30 | rm(failed) | rn(n) | t); }
    void ldar(int log, Reg t, Reg n) { put(LDAR | uint32_t(log) << 30 | rn(n) | t); }
    void stlr(int log, Reg t, Reg n) { put(STLR | uint32_t(log) << 30 | rn(n) | t); }
    static constexpr uint32_t LDAR = 0x08DFFC00, STLR = 0x089FFC00;
    void ldaxp(Reg a, Reg b, Reg n) { put(0xC87F8000u | uint32_t(b) << 10 | rn(n) | a); }
    void stlxp(Reg failed, Reg a, Reg b, Reg n) { put(0xC8208000u | rm(failed) | uint32_t(b) << 10 | rn(n) | a); }
    void nothing() { put(0xD503201Fu); }
    void barrier() { put(0xD5033BBFu); }
    void pause() { put(0xD5033FDFu); }
    void barrierAfterLoad() { put(0xD50339BFu); }
    void barrierBeforeStore() { put(0xD5033ABFu); }

    // Vectors.
    void v3(uint32_t word, int d, int n, int m) { put(word | rm(m) | rn(n) | uint32_t(d)); }
    void v2(uint32_t word, int d, int n) { put(word | rn(n) | uint32_t(d)); }
    void vmov(int d, int n) { v3(ORR, d, n, n); }
    void vnot(int d, int n) { v2(misc(1, 0, 5), d, n); }
    void vzero(int d) { put(0x6F00E400u | uint32_t(d)); }
    void ext(int d, int n, int m, int bytes) { put(0x6E000000u | rm(m) | uint32_t(bytes) << 11 | rn(n) | uint32_t(d)); }
    void lookUp(int d, int table, int places) { put(0x4E000000u | rm(places) | rn(table) | uint32_t(d)); }
    static constexpr uint32_t lane(int log, int index) { return (uint32_t(index) << (log + 1) | 1u << log) << 16; }
    void repeatLane(int log, int d, int n, int index) { put(0x4E000400u | lane(log, index) | rn(n) | uint32_t(d)); }
    void moveLane(int log, int d, int to, int n, int from) { put(0x6E000400u | lane(log, to) | uint32_t(from) << (11 + log) | rn(n) | uint32_t(d)); }
    void laneFrom(int log, int d, int index, Reg n) { put(0x4E001C00u | lane(log, index) | rn(n) | uint32_t(d)); }
    void laneTo(int log, Reg d, int n, int index) { put(0x0E003C00u | uint32_t(log == 3) << 30 | lane(log, index) | rn(n) | uint32_t(d)); }
    void vshl(int log, int d, int n, int by) { put(0x4F005400u | uint32_t((8 << log) + by) << 16 | rn(n) | uint32_t(d)); }
    void vshr(bool isSigned, int log, int d, int n, int by) { put((isSigned ? 0x4F000400u : 0x6F000400u) | uint32_t((16 << log) - by) << 16 | rn(n) | uint32_t(d)); }
    void vshrAdd(int log, int d, int n, int by) { put(0x6F001400u | uint32_t((16 << log) - by) << 16 | rn(n) | uint32_t(d)); }
    void roundNarrow(bool upper, int log, int d, int n, int by) { put(0x0F008C00u | uint32_t(upper) << 30 | uint32_t((16 << log) - by) << 16 | rn(n) | uint32_t(d)); }
    void lengthen(bool isSigned, int log, int d, int n, bool upper = false) { put((isSigned ? 0x0F00A400u : 0x2F00A400u) | uint32_t(upper) << 30 | uint32_t(8 << log) << 16 | rn(n) | uint32_t(d)); }
    // Repeats a byte everywhere, or as the highest byte of every 32 bits.
    void repeatByte(int d, int value) { constant(d, value, 14); }
    void repeatHigh(int d, int value) { constant(d, value, 6); }
    void constant(int d, int value, uint32_t kind) { put(0x4F000400u | uint32_t(value >> 5) << 16 | kind << 12 | uint32_t(value & 31) << 5 | uint32_t(d)); }

    // Single fractions: 0 times, 1 divided by, 2 plus, 3 minus.
    static constexpr uint32_t single(bool wide, uint32_t op) { return 0x1E200800u | uint32_t(wide) << 22 | op << 12; }
    // And with one operand: 0 move, 1 without sign, 2 other sign, 3 root, 8 to 11 and 15 round to
    // the nearest, up, down, towards zero and as set.
    static constexpr uint32_t alone(bool wide, uint32_t op) { return 0x1E204000u | uint32_t(wide) << 22 | op << 15; }
    void toDouble(int d, int n) { v2(0x1E22C000u, d, n); }
    void toSingle(int d, int n) { v2(0x1E624000u, d, n); }
    // Two multiplied and a third added, rounded only once. `kind`: 0 for a + n * m, 1 for a - n * m,
    // 2 for -a - n * m, 3 for -a + n * m.
    void fused(bool wide, int kind, int d, int n, int m, int a) {
        put(0x1F000000u | uint32_t(wide) << 22 | uint32_t(kind >> 1) << 21 | rm(m) | uint32_t(kind & 1) << 15 | uint32_t(a) << 10 | rn(n) | uint32_t(d));
    }
    void lookUpTwo(int d, int table, int places) { put(0x4E002000u | rm(places) | rn(table) | uint32_t(d)); }
    void compareFloat(bool wide, int n, int m) { put(0x1E202000u | uint32_t(wide) << 22 | rm(m) | rn(n)); }
    void compareFloatIf(bool wide, int n, int m, int otherwise, Cond c) { put(0x1E200400u | uint32_t(wide) << 22 | rm(m) | uint32_t(c) << 12 | rn(n) | uint32_t(otherwise)); }
    void chooseFloat(bool wide, int d, int n, int m, Cond c) { put(0x1E200C00u | uint32_t(wide) << 22 | rm(m) | uint32_t(c) << 12 | rn(n) | uint32_t(d)); }
    void floatToWhole(bool x, bool wide, Reg d, int n) { put(0x1E380000u | sf(x) | uint32_t(wide) << 22 | rn(n) | uint32_t(d)); }
    void wholeToFloat(bool x, bool wide, int d, Reg n) { put(0x1E220000u | sf(x) | uint32_t(wide) << 22 | rn(n) | uint32_t(d)); }
    void wholeToFloatUnsigned(int d, Reg n) { put(0x9E630000u | rn(n) | uint32_t(d)); }  // both of 64 bits
    void moveFloat(bool wide, int d, int n) { put(0x1E204000u | uint32_t(wide) << 22 | rn(n) | uint32_t(d)); }  // clears the rest
    void toVector32(int v, Reg n) { put(0x1E270000u | rn(n) | uint32_t(v)); }
    void fromVector64(Reg d, int v) { put(0x9E660000u | rn(v) | uint32_t(d)); }
    void readRounding(Reg d) { put(0xD53B4400u | uint32_t(d)); }
    void writeRounding(Reg n) { put(0xD51B4400u | uint32_t(n)); }
    // Loads of up to 8 bytes clear the rest of the register.
    void ldrV(int log, int t, Reg n, int64_t offset = 0) {
        if (log == 4) return ldrQ(t, n, offset);
        memory(0x3D400000u | uint32_t(log) << 30, 0x3C400000u | uint32_t(log) << 30, t, n, offset, log);
    }
    void strV(int log, int t, Reg n, int64_t offset = 0) {
        if (log == 4) return strQ(t, n, offset);
        memory(0x3D000000u | uint32_t(log) << 30, 0x3C000000u | uint32_t(log) << 30, t, n, offset, log);
    }
    void ldapr(int log, Reg t, Reg n) { put(LDAPR | uint32_t(log) << 30 | rn(n) | t); }
    static constexpr uint32_t LDAPR = 0x38BFC000;
    // The same, and stores that keep the order, at a distance from -256 to 255.
    void ldapur(int log, Reg t, Reg n, int64_t offset) { put(LDAPUR | uint32_t(log) << 30 | (uint32_t(offset) & 0x1FF) << 12 | rn(n) | t); }
    void stlur(int log, Reg t, Reg n, int64_t offset) { put(STLUR | uint32_t(log) << 30 | (uint32_t(offset) & 0x1FF) << 12 | rn(n) | t); }
    static constexpr uint32_t LDAPUR = 0x19400000, STLUR = 0x19000000;

    // Reads memory into `old` and changes it by `s`, at once and in order with all else.
    enum class Atomic : uint32_t { Add = 0x38E00000, Clear = 0x38E01000, Flip = 0x38E02000, Set = 0x38E03000, Swap = 0x38E08000 };
    void atomic(Atomic what, int log, Reg s, Reg old, Reg n) { put(uint32_t(what) | uint32_t(log) << 30 | rm(s) | rn(n) | old); }
    // Puts `with` there if it finds `old`, which then is what was there.
    void compareSwap(int log, Reg old, Reg with, Reg n) { put(0x08E0FC00u | uint32_t(log) << 30 | rm(old) | rn(n) | with); }

    // The check sum of the program's processor, over so many bytes more.
    void checkSum(int log, Reg d, Reg n, Reg m) { put(0x1AC05000u | uint32_t(log == 3) << 31 | uint32_t(log) << 10 | rm(m) | rn(n) | d); }

    void toVector(Reg v, Reg n) { put(0x9E670000u | rn(n) | v); }
    void fromVector(Reg d, Reg v) { put(0x1E260000u | rn(v) | d); }
    void countBits(Reg v, Reg n) { put(0x0E205800u | rn(n) | v); }
    // The larger of each two of the four numbers, both in the lower half.
    void largestOfPairs(int d, int n) { v3(same(1, 2, 0x14), d, n, n); }
    void addAcross(Reg v, Reg n) { put(0x0E31B800u | rn(n) | v); }
    void fill(int log, Reg v, Reg n) { put(0x4E000C00u | 1u << (16 + log) | rn(n) | v); }

    // Jumps.
    void br(Reg n) { put(0xD61F0000u | rn(n)); }
    void blr(Reg n) { put(0xD63F0000u | rn(n)); }
    void ret() { put(0xD65F03C0u); }
    static uint32_t jumpFrom(const uint32_t* at, const uint32_t* to) { return 0x14000000u | (uint32_t(to - at) & 0x03FFFFFF); }
    static uint32_t callFrom(const uint32_t* at, const uint32_t* to) { return 0x94000000u | (uint32_t(to - at) & 0x03FFFFFF); }
    void jump(const uint32_t* to) { put(jumpFrom(code, to)); }
    void call(const uint32_t* to) { put(callFrom(code, to)); }

    void adr(Reg d, Label& to) { use(to, 0x10000000u | uint32_t(d)); }
    void b(Label& to) { use(to, 0x14000000u); }
    void bl(Label& to) { use(to, 0x94000000u); }
    void b(Cond c, Label& to) { use(to, 0x54000000u | c); }
    void cbz(bool x, Reg t, Label& to) { use(to, 0x34000000u | sf(x) | t); }
    void cbnz(bool x, Reg t, Label& to) { use(to, 0x35000000u | sf(x) | t); }
    void tbz(Reg t, int bit, Label& to) { use(to, 0x36000000u | uint32_t(bit >> 5) << 31 | uint32_t(bit & 31) << 19 | t); }
    void tbnz(Reg t, int bit, Label& to) { use(to, 0x37000000u | uint32_t(bit >> 5) << 31 | uint32_t(bit & 31) << 19 | t); }

    void bind(Label& label) {
        label.at = code;
        for (int n = label.last; n >= 0; n = uses[size_t(n)].before) aim(uses[size_t(n)].at, code);
    }

    static bool bitmask(bool x, uint64_t imm, uint32_t& bits) {
        if (!x) imm = (imm & 0xFFFFFFFF) | imm << 32;
        if (imm == 0 || imm == ~0ull) return false;
        int size = 64;
        while (size > 2) {
            const int half = size / 2;
            const uint64_t mask = (1ull << half) - 1;
            if ((imm & mask) != (imm >> half & mask)) break;
            size = half;
        }
        const uint64_t mask = size == 64 ? ~0ull : (1ull << size) - 1;
        const uint64_t part = imm & mask;
        const int ones = __builtin_popcountll(part);
        // The run of ones starts where a one follows a zero, going round.
        for (int rotation = 0; rotation < size; rotation++) {
            const uint64_t turned = rotation == 0 ? part : (part << rotation | part >> (size - rotation)) & mask;
            if (turned == (1ull << ones) - 1) {
                const uint32_t length = uint32_t(~(size * 2 - 1)) & 0x3F;
                bits = uint32_t(size == 64) << 12 | uint32_t(rotation) << 6 | length | uint32_t(ones - 1);
                return true;
            }
        }
        return false;
    }

private:
    static uint32_t sf(bool x) { return uint32_t(x) << 31; }
    static uint32_t rn(Reg r) { return uint32_t(r) << 5; }
    static uint32_t rm(Reg r) { return uint32_t(r) << 16; }

    void use(Label& label, uint32_t word) {
        uint32_t* here = code;
        put(word);
        if (full) return;
        if (label.at) return aim(here, label.at);
        uses.push_back({here, label.last});
        label.last = int(uses.size()) - 1;
        label.count++;
    }
protected:
    static void aim(uint32_t* from, const uint32_t* to) {
        const uint32_t distance = uint32_t(to - from);
        if ((*from & 0x7C000000u) == 0x14000000u) *from |= distance & 0x03FFFFFF;
        else if ((*from & 0x7E000000u) == 0x36000000u) *from |= (distance & 0x3FFF) << 5;
        else *from |= (distance & 0x7FFFF) << 5;
    }
};

}  // namespace cpu
