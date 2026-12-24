// Writes ARMv8.0 instructions into memory. Nothing newer is used unless its name says so.
#pragma once
#include <cstdint>
#include <cstring>

namespace cpu {

using Reg = int;
constexpr Reg ZR = 31;

enum Cond : uint8_t { EQ, NE, HS, LO, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL };
constexpr Cond opposite(Cond c) { return Cond(c ^ 1); }

enum Shift : uint8_t { LSL, LSR, ASR, ROR };

// A place in the code that is jumped to before or after it is known.
struct Label {
    static constexpr int MAX = 12;
    uint32_t* at = nullptr;
    uint32_t* uses[MAX];
    int count = 0;
};

struct Assembler {
    uint32_t* code = nullptr;  // where the next instruction goes
    uint32_t* limit = nullptr;
    bool full = false;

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
    void ldpQ(Reg a, Reg b, Reg n, int offset) { put(0xAD400000u | (uint32_t(offset / 16) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }
    void stpQ(Reg a, Reg b, Reg n, int offset) { put(0xAD000000u | (uint32_t(offset / 16) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }
    void ldpD(Reg a, Reg b, Reg n, int offset) { put(0x6D400000u | (uint32_t(offset / 8) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }
    void stpD(Reg a, Reg b, Reg n, int offset) { put(0x6D000000u | (uint32_t(offset / 8) & 0x7F) << 15 | uint32_t(b) << 10 | rn(n) | a); }

    // Memory that other threads change at the same time.
    void ldaxr(int log, Reg t, Reg n) { put(0x085FFC00u | uint32_t(log) << 30 | rn(n) | t); }
    void stlxr(int log, Reg failed, Reg t, Reg n) { put(0x0800FC00u | uint32_t(log) << 30 | rm(failed) | rn(n) | t); }
    void ldar(int log, Reg t, Reg n) { put(LDAR | uint32_t(log) << 30 | rn(n) | t); }
    void stlr(int log, Reg t, Reg n) { put(STLR | uint32_t(log) << 30 | rn(n) | t); }
    static constexpr uint32_t LDAR = 0x08DFFC00, STLR = 0x089FFC00;
    void ldaxp(Reg a, Reg b, Reg n) { put(0xC87F8000u | uint32_t(b) << 10 | rn(n) | a); }
    void stlxp(Reg failed, Reg a, Reg b, Reg n) { put(0xC8208000u | rm(failed) | uint32_t(b) << 10 | rn(n) | a); }
    void barrier() { put(0xD5033BBFu); }
    void barrierAfterLoad() { put(0xD50339BFu); }
    void barrierBeforeStore() { put(0xD5033ABFu); }

    // Vectors, as far as whole numbers need them.
    void toVector(Reg v, Reg n) { put(0x9E670000u | rn(n) | v); }
    void fromVector(Reg d, Reg v) { put(0x1E260000u | rn(v) | d); }
    void countBits(Reg v, Reg n) { put(0x0E205800u | rn(n) | v); }
    void addAcross(Reg v, Reg n) { put(0x0E31B800u | rn(n) | v); }
    void fill(int log, Reg v, Reg n) { put(0x4E000C00u | 1u << (16 + log) | rn(n) | v); }

    // Jumps.
    void br(Reg n) { put(0xD61F0000u | rn(n)); }
    void blr(Reg n) { put(0xD63F0000u | rn(n)); }
    void ret() { put(0xD65F03C0u); }
    void jump(const uint32_t* to) { put(0x14000000u | (uint32_t(to - code) & 0x03FFFFFF)); }
    void call(const uint32_t* to) { put(0x94000000u | (uint32_t(to - code) & 0x03FFFFFF)); }

    void b(Label& to) { use(to, 0x14000000u); }
    void b(Cond c, Label& to) { use(to, 0x54000000u | c); }
    void cbz(bool x, Reg t, Label& to) { use(to, 0x34000000u | sf(x) | t); }
    void cbnz(bool x, Reg t, Label& to) { use(to, 0x35000000u | sf(x) | t); }
    void tbz(Reg t, int bit, Label& to) { use(to, 0x36000000u | uint32_t(bit >> 5) << 31 | uint32_t(bit & 31) << 19 | t); }
    void tbnz(Reg t, int bit, Label& to) { use(to, 0x37000000u | uint32_t(bit >> 5) << 31 | uint32_t(bit & 31) << 19 | t); }

    void bind(Label& label) {
        label.at = code;
        for (int i = 0; i < label.count; i++) aim(label.uses[i], code);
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
        if (label.at) aim(here, label.at);
        else if (label.count < Label::MAX) label.uses[label.count++] = here;
        else full = true;
    }
    static void aim(uint32_t* from, const uint32_t* to) {
        const uint32_t distance = uint32_t(to - from);
        if ((*from & 0x7C000000u) == 0x14000000u) *from |= distance & 0x03FFFFFF;
        else if ((*from & 0x7E000000u) == 0x36000000u) *from |= (distance & 0x3FFF) << 5;
        else *from |= (distance & 0x7FFFF) << 5;
    }
};

}  // namespace cpu
