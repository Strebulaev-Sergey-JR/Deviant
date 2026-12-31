// The last step for x86: every value of the IR in a slot of its own. See backend.h and code.h.
//
// Nothing lives in a register from one instruction of the IR to the next: each one loads what it
// needs into eax, ecx, edx and xmm0, xmm1, and writes its result to its slot. A value of 64 bits is
// two words, the lower one first. Constants, addresses of symbols and slots, and arguments are not
// kept at all but made where they are used. A value that only its own block uses gives its slot to
// the next one after the last use.
#include "backend.h"

#if CLR_X86
#include <algorithm>
#include <unordered_set>

#include "helpers.h"
#include "x86.h"

namespace clr {

namespace {

using namespace x86;

// Below the word that keeps the lowest address of the frame: 16 bytes for a moment.
constexpr i32 LOWEST = -4, SCRATCH = -24;
constexpr u32 FIXED = 24;
constexpr u32 LEAST_OUTGOING = 32;       // the functions of ours take no more
constexpr u32 LONGEST_UNROLLED = 64;

struct Emitter {
    Compiler& c;
    Asm a;
    struct Jump { u32 at; u32 label; };
    std::vector<Jump> jumps;
    std::vector<u32> labels;             // the first ones are the blocks
    struct Way { u32 label; Exit exit; i32 il; i32 region; };
    std::vector<Way> ways;
    std::vector<Line> lines;
    struct Run { u32 start, end; i32 region; };
    std::vector<Run> runs;
    struct Table { u32 at, from, label; };
    std::vector<Table> tables;

    u32 depth = FIXED, frame = 0, outgoing = LEAST_OUTGOING;
    const Block* block = nullptr;

    explicit Emitter(Compiler& compiler) : c(compiler) {}

    // ---- Where things are

    static bool wide(const Ins* ins) { return ins->kind == K::I64 || ins->kind == K::F64; }
    static const Place& placeOf(const Ins* param) { return *static_cast<const Place*>(param->ref); }
    // The one argument that comes in no place: the thread, which ARM64 keeps in a register.
    static bool isThread(const Ins* ins) { return ins->op == Op::Param && placeOf(ins).where == Place::Integer && placeOf(ins).number == THREAD_REGISTER; }
    static bool madeAgain(const Ins* ins) {
        return ins->op == Op::Const || ins->op == Op::Sym || ins->op == Op::SlotAddr || (ins->op == Op::Param && !isThread(ins));
    }
    static bool needsSlot(const Ins* ins) { return ins->kind != K::None && !madeAgain(ins); }

    // Where the value of an instruction is in memory, as a distance from ebp; 0 when it is nowhere.
    i32 homeOf(const Ins* ins) const {
        if (ins->op == Op::Param && !isThread(ins)) return placeOf(ins).size ? 0 : i32(8 + placeOf(ins).offset);
        if (madeAgain(ins)) return 0;
        if (!ins->position) fatal("v%u of %s has no slot\n%s", ins->id, nameOf(c.method).c_str(), c.print().c_str());
        return ins->position;
    }
    // Of a slot the compiler knows. One that was placed at 0 is the frame itself.
    static i32 slotAt(const Slot* slot) { return slot->offset; }

    void symbol(u8 to, SymKind kind, void* of, i64 plus) {
        const u32 where = a.movImm(to, 0);
        fix(Fix::Whole, kind, of, plus, where);
    }
    void fix(decltype(Fix::how) how, SymKind kind, void* of, i64 plus, u32 where) {
        Fix one{};
        one.how = how;
        one.size = 4;
        one.kind = kind;
        one.at = where;
        one.of = of;
        one.plus = plus;
        c.fixes.push_back(one);
    }

    // Loads one word of a value into a register. Leaves the flags alone, and every other register.
    void word(u8 to, const Ins* v, u32 n = 0) {
        switch (v->op) {
            case Op::Const: a.movImm(to, wide(v) ? u32(u64(v->imm) >> n * 32) : n ? 0 : u32(v->imm)); return;
            case Op::Sym:
                if (n) a.movImm(to, 0);
                else symbol(to, v->sym, v->ref, v->imm);
                return;
            case Op::SlotAddr:
                if (n) a.movImm(to, 0);
                else a.lea(to, at(EBP, i32(slotAt(static_cast<const Slot*>(v->ref)) + v->imm)));
                return;
            case Op::Param:
                if (isThread(v)) break;
                if (placeOf(v).size) {                       // a struct among the arguments: its address
                    if (n) a.movImm(to, 0);
                    else a.lea(to, at(EBP, homeOfStruct(v)));
                } else if (!n || memorySize(placeOf(v).mem) == 8) {
                    a.load(to, at(EBP, i32(8 + placeOf(v).offset + n * 4)));
                } else {
                    a.movImm(to, 0);
                }
                return;
            default: break;
        }
        if (n && !wide(v)) a.movImm(to, 0);
        else a.load(to, at(EBP, homeOf(v) + i32(n * 4)));
    }
    static i32 homeOfStruct(const Ins* param) { return i32(8 + placeOf(param).offset); }

    void result(const Ins* ins, u8 from, u32 n = 0) { a.store(at(EBP, homeOf(ins) + i32(n * 4)), from); }
    void resultPair(const Ins* ins) {    // eax and edx, as far as the value is wide
        result(ins, EAX);
        if (wide(ins)) result(ins, EDX, 1);
    }
    void resultReal(const Ins* ins, u8 xmm) { a.storeReal(wide(ins), at(EBP, homeOf(ins)), xmm); }
    void copy(const Ins* to, const Ins* from) {
        word(EAX, from);
        result(to, EAX);
        if (wide(to)) {
            word(EAX, from, 1);
            result(to, EAX, 1);
        }
    }

    // A value as eight bytes in memory: where it is, or put aside.
    Mem inMemory(const Ins* v) {
        if (wide(v) && homeOf(v)) return at(EBP, homeOf(v));
        for (u32 n = 0; n < 2; n++) {
            word(EAX, v, n);
            a.store(at(EBP, SCRATCH + i32(n * 4)), EAX);
        }
        return at(EBP, SCRATCH);
    }
    void real(u8 xmm, const Ins* v) {    // uses eax
        const bool isWide = v->kind == K::F64 || v->kind == K::I64;
        if (v->op != Op::Const) return a.loadReal(isWide, xmm, at(EBP, homeOf(v)));
        if (isWide) return a.loadReal(true, xmm, inMemory(v));
        word(EAX, v);
        a.movd(xmm, EAX);
    }

    // ---- Jumps and the like

    u32 newLabel() { labels.push_back(~0u); return u32(labels.size() - 1); }
    void bind(u32 label) { labels[label] = a.here(); }
    void go(u32 label) { jumps.push_back({a.jmp(), label}); }
    void goIf(Cc cc, u32 label) { jumps.push_back({a.jcc(cc), label}); }
    void line(i32 il) {
        if (lines.empty() || lines.back().il != il) lines.push_back({a.here(), il});
    }
    u32 exitTo(Exit exit, i32 il) {
        for (const Way& way : ways) if (way.exit == exit && way.il == il && way.region == block->region) return way.label;
        ways.push_back({newLabel(), exit, il, block->region});
        return ways.back().label;
    }

    void callTo(SymKind kind, void* of) {
        const u32 where = a.call();
        fix(Fix::Branch, kind, of, 0, where);
    }
    template <class F> void ours(F* function) { callTo(SymKind::Raw, veneer(reinterpret_cast<void*>(function))); }
    // The words of the arguments of such a function, from the first one on.
    void give(u32 number, const Ins* v, u32 n = 0) {
        word(EAX, v, n);
        a.store(at(ESP, i32(number * 4)), EAX);
    }
    void giveWhole(u32 number, const Ins* v) {   // both words
        give(number, v, 0);
        give(number + 1, v, 1);
    }
    u32 giveReal(u32 number, const Ins* v) {
        give(number, v, 0);
        if (v->kind != K::F64) return number + 1;
        give(number + 1, v, 1);
        return number + 2;
    }

    // ---- Comparisons

    // Sets the flags, and says on which condition the comparison holds.
    Cc compare(const Ins* ins) {
        const Ins* left = ins->in[0];
        const Ins* right = ins->in[1];
        const Cond cond = ins->cond;
        if (cond >= Cond::FEq) {
            const bool isWide = left->kind == K::F64;
            real(XMM0, left);
            real(XMM1, right);
            // ucomis sets ZF, PF and CF, all three when one of them is no number.
            const bool turned = cond == Cond::FLt || cond == Cond::FLe || cond == Cond::FGtU || cond == Cond::FGeU;
            a.ucomi(isWide, turned ? XMM1 : XMM0, turned ? XMM0 : XMM1);
            switch (cond) {
                case Cond::FEq: case Cond::FNe: {
                    const bool equal = cond == Cond::FEq;
                    a.set(equal ? Cc::E : Cc::NE, EAX);
                    a.set(equal ? Cc::NP : Cc::P, ECX);
                    if (equal) a.and8(EAX, ECX);
                    else a.or8(EAX, ECX);
                    a.test8(EAX, EAX);
                    return Cc::NE;
                }
                case Cond::FGt: case Cond::FLt: return Cc::A;
                case Cond::FGe: case Cond::FLe: return Cc::AE;
                case Cond::FLtU: case Cond::FGtU: return Cc::B;
                default: return Cc::BE;
            }
        }
        static constexpr Cc all[] = {Cc::E, Cc::NE, Cc::L, Cc::LE, Cc::G, Cc::GE, Cc::B, Cc::BE, Cc::A, Cc::AE};
        // Both of them: a pointer of this width may meet a symbol that is called wide.
        if (!(left->kind == K::I64 && right->kind == K::I64)) {
            word(EAX, left);
            word(ECX, right);
            a.alu(Alu::Cmp, EAX, ECX);
            return all[int(cond)];
        }
        if (cond == Cond::Eq || cond == Cond::Ne) {
            word(EAX, left);
            word(ECX, right);
            a.alu(Alu::Xor, EAX, ECX);
            word(EDX, left, 1);
            word(ECX, right, 1);
            a.alu(Alu::Xor, EDX, ECX);
            a.alu(Alu::Or, EAX, EDX);
            return all[int(cond)];
        }
        // A subtraction through both words tells "less" and "not less"; the others are these turned.
        Cond as = cond;
        if (cond == Cond::Gt || cond == Cond::Le || cond == Cond::GtU || cond == Cond::LeU) {
            std::swap(left, right);
            as = swapped(cond);
        }
        word(EAX, left);
        word(ECX, right);
        a.alu(Alu::Cmp, EAX, ECX);
        word(EDX, left, 1);
        word(ECX, right, 1);
        a.alu(Alu::Sbb, EDX, ECX);
        return all[int(as)];
    }
    Cc test(const Ins* v) {
        word(EAX, v);
        if (v->kind == K::I64) {
            word(ECX, v, 1);
            a.alu(Alu::Or, EAX, ECX);
        } else {
            a.test(EAX, EAX);
        }
        return Cc::NE;
    }

    // ---- Whole numbers

    static Alu aluOf(Op op) {
        switch (op) {
            case Op::Add: case Op::AddOvf: case Op::AddOvfU: return Alu::Add;
            case Op::Sub: case Op::SubOvf: case Op::SubOvfU: return Alu::Sub;
            case Op::And: return Alu::And;
            case Op::Or: return Alu::Or;
            default: return Alu::Xor;
        }
    }
    void binary(const Ins* ins) {
        const Ins *const x = ins->in[0], *const y = ins->in[1];
        const Alu op = aluOf(ins->op);
        word(EAX, x);
        word(ECX, y);
        a.alu(op, EAX, ECX);
        if (wide(ins)) {
            word(EDX, x, 1);
            word(ECX, y, 1);
            a.alu(op == Alu::Add ? Alu::Adc : op == Alu::Sub ? Alu::Sbb : op, EDX, ECX);
        }
    }

    void multiply(const Ins* ins) {
        const Ins *const x = ins->in[0], *const y = ins->in[1];
        if (!wide(ins)) {
            word(EAX, x);
            word(ECX, y);
            a.imul(EAX, ECX);
            return result(ins, EAX);
        }
        word(ECX, x, 1);
        word(EAX, y);
        a.imul(ECX, EAX);
        word(EAX, x);
        word(EDX, y, 1);
        a.imul(EAX, EDX);
        a.alu(Alu::Add, ECX, EAX);
        word(EAX, x);
        word(EDX, y);
        a.unary(Unary::Mul, EDX);
        a.alu(Alu::Add, EDX, ECX);
        resultPair(ins);
    }

    void divide(const Ins* ins) {
        const Ins *const x = ins->in[0], *const y = ins->in[1];
        const bool isSigned = ins->op == Op::Div || ins->op == Op::Rem;
        const bool wantsRest = ins->op == Op::Rem || ins->op == Op::RemU;
        line(ins->il);
        if (wide(ins)) {
            word(EAX, y);
            word(ECX, y, 1);
            a.alu(Alu::Or, EAX, ECX);
            goIf(Cc::E, exitTo(Exit::Divide, ins->il));
            giveWhole(0, x);
            giveWhole(2, y);
            if (isSigned) ours(wantsRest ? x86help::rest : x86help::divide);
            else ours(wantsRest ? x86help::restU : x86help::divideU);
            return resultPair(ins);
        }
        word(EAX, x);
        word(ECX, y);
        a.test(ECX, ECX);
        goIf(Cc::E, exitTo(Exit::Divide, ins->il));
        const u32 done = newLabel();
        if (isSigned) {
            // The processor faults on the smallest number by -1, where this is to give it back.
            const u32 usual = newLabel();
            a.aluImm(Alu::Cmp, ECX, -1);
            goIf(Cc::NE, usual);
            if (wantsRest) a.movImm(EDX, 0);
            else a.unary(Unary::Neg, EAX);
            go(done);
            bind(usual);
            a.cdq();
            a.unary(Unary::Idiv, ECX);
        } else {
            a.movImm(EDX, 0);
            a.unary(Unary::Div, ECX);
        }
        bind(done);
        result(ins, wantsRest ? EDX : EAX);
    }

    void shiftBy(const Ins* ins) {
        const Ins *const x = ins->in[0], *const y = ins->in[1];
        const Shift op = ins->op == Op::Shl ? Shift::Shl : ins->op == Op::Shr ? Shift::Sar : Shift::Shr;
        word(EAX, x);
        word(ECX, y);
        if (!wide(ins)) {
            a.shiftCl(op, EAX);          // the processor takes the count modulo 32, as ARM64 does
            return result(ins, EAX);
        }
        word(EDX, x, 1);
        // These take the count modulo 32 as well; the sixth bit is looked at after.
        const u32 done = newLabel();
        if (ins->op == Op::Shl) {
            a.shld(EDX, EAX);
            a.shiftCl(Shift::Shl, EAX);
            a.testClImm(32);
            goIf(Cc::E, done);
            a.mov(EDX, EAX);
            a.movImm(EAX, 0);
        } else {
            a.shrd(EAX, EDX);
            a.shiftCl(op, EDX);
            a.testClImm(32);
            goIf(Cc::E, done);
            a.mov(EAX, EDX);
            if (op == Shift::Sar) a.shiftImm(Shift::Sar, EDX, 31);
            else a.movImm(EDX, 0);
        }
        bind(done);
        resultPair(ins);
    }

    void overflow(const Ins* ins) {
        line(ins->il);
        if (ins->op == Op::MulOvf || ins->op == Op::MulOvfU) {
            const bool isSigned = ins->op == Op::MulOvf;
            if (wide(ins)) {
                giveWhole(0, ins->in[0]);
                giveWhole(2, ins->in[1]);
                if (isSigned) ours(x86help::mulOvf);
                else ours(x86help::mulOvfU);
                return resultPair(ins);
            }
            word(EAX, ins->in[0]);
            word(ECX, ins->in[1]);
            if (isSigned) a.imul(EAX, ECX);
            else a.unary(Unary::Mul, ECX);
            goIf(Cc::O, exitTo(Exit::Overflow, ins->il));
            return result(ins, EAX);
        }
        binary(ins);
        const bool isSigned = ins->op == Op::AddOvf || ins->op == Op::SubOvf;
        goIf(isSigned ? Cc::O : Cc::B, exitTo(Exit::Overflow, ins->il));
        resultPair(ins);
    }

    // ---- Real numbers and conversions

    void toReal(const Ins* ins) {
        const Ins* const x = ins->in[0];
        const bool isSigned = ins->op == Op::IntToF;
        const Mem to = at(EBP, homeOf(ins));
        if (x->kind != K::I64) {
            word(EAX, x);
            if (isSigned) {
                a.intToReal(wide(ins), XMM0, EAX);
                return resultReal(ins, XMM0);
            }
            a.store(at(EBP, SCRATCH), EAX);
            a.storeImm(at(EBP, SCRATCH + 4), 0);
            a.fild64(at(EBP, SCRATCH));
            return a.fstp(wide(ins), to);
        }
        if (isSigned) {
            a.fild64(inMemory(x));
            return a.fstp(wide(ins), to);
        }
        giveWhole(0, x);
        if (wide(ins)) ours(x86help::fromULong);
        else ours(x86help::fromULongF);
        a.fstp(wide(ins), to);
    }

    void toWhole(const Ins* ins) {
        const Ins* const x = ins->in[0];
        real(XMM0, x);
        if (x->kind == K::F32) a.realToReal(true, XMM0, XMM0);
        a.storeReal(true, at(ESP), XMM0);
        const bool isSigned = ins->op == Op::FToInt;
        if (wide(ins)) {
            if (isSigned) ours(x86help::toLong);
            else ours(x86help::toULong);
        } else {
            if (isSigned) ours(x86help::toInt);
            else ours(x86help::toUInt);
        }
        resultPair(ins);
    }

    // A function of ours that takes real numbers and gives one.
    template <class D, class F> void realFunction(const Ins* ins, D* forDouble, F* forFloat) {
        u32 number = 0;
        for (const Ins* const input : ins->in) if (input) number = giveReal(number, input);
        if (wide(ins)) ours(forDouble);
        else ours(forFloat);
        a.fstp(wide(ins), at(EBP, homeOf(ins)));
    }

    void realBinary(const Ins* ins, Sse op) {
        real(XMM0, ins->in[0]);
        real(XMM1, ins->in[1]);
        a.real(op, wide(ins), XMM0, XMM1);
        resultReal(ins, XMM0);
    }

    // FNeg and FAbs change one bit, of numbers and of what is none.
    void signBit(const Ins* ins) {
        const Ins* const x = ins->in[0];
        const bool negate = ins->op == Op::FNeg;
        const u32 top = wide(ins) ? 1 : 0;
        if (top) {
            word(EAX, x);
            result(ins, EAX);
        }
        word(EAX, x, top);
        a.aluImm(negate ? Alu::Xor : Alu::And, EAX, i32(negate ? 0x80000000u : 0x7FFFFFFFu));
        result(ins, EAX, top);
    }

    // ---- Memory

    // The address of an access: ecx and what is added to it. Uses edx.
    Mem address(const Ins* ins) {
        word(ECX, ins->in[0]);
        if (ins->in[1] && (ins->op == Op::Load || ins->op == Op::Store || ins->op == Op::StoreRef)) {
            word(EDX, ins->in[1]);
            a.lea(ECX, {ECX, 0, EDX, ins->shift});
        }
        return at(ECX, i32(ins->imm));
    }

    void load(const Ins* ins) {
        line(ins->il);
        const Mem from = address(ins);
        switch (ins->mem) {
            case M::I8: a.load8(EAX, from, true); break;
            case M::U8: a.load8(EAX, from, false); break;
            case M::I16: a.load16(EAX, from, true); break;
            case M::U16: a.load16(EAX, from, false); break;
            case M::I32: case M::F32: a.load(EAX, from); break;
            default:
                // In one piece, so that others never see half of it.
                a.movq(XMM0, from);
                return a.movq(at(EBP, homeOf(ins)), XMM0);
        }
        result(ins, EAX);
        if (wide(ins)) {
            a.movImm(EAX, 0);
            result(ins, EAX, 1);
        }
    }

    void store(const Ins* ins) {
        line(ins->il);
        const Ins* const value = ins->in[2];
        const Mem to = address(ins);
        if (ins->op == Op::StoreRef) {
            word(EAX, value);
            a.store(to, EAX);            // in its order among the other stores, as all of x86 are
            if (value->op == Op::Const && !value->imm) return;
            a.store(at(ESP), EAX);
            return ours(static_cast<void (*)(Object*)>(shade));
        }
        switch (memorySize(ins->mem)) {
            case 1: word(EAX, value); return a.store8(to, EAX);
            case 2: word(EAX, value); return a.store16(to, EAX);
            case 4: word(EAX, value); return a.store(to, EAX);
            default:
                a.movq(XMM0, inMemory(value));
                return a.movq(to, XMM0);
        }
    }

    // `size` bytes from [ecx] to [eax], or zeroes to [eax]. Uses eax, ecx, edx and the scratch.
    void bytes(u32 size, bool zero) {
        u32 done = 0;
        if (size > LONGEST_UNROLLED) {
            a.storeImm(at(EBP, SCRATCH), size / 4);
            const u32 again = newLabel();
            bind(again);
            if (zero) {
                a.storeImm(at(EAX), 0);
            } else {
                a.load(EDX, at(ECX));
                a.store(at(EAX), EDX);
                a.aluImm(Alu::Add, ECX, 4);
            }
            a.aluImm(Alu::Add, EAX, 4);
            a.decMem(at(EBP, SCRATCH));
            goIf(Cc::NE, again);
            size %= 4;
        }
        for (const u32 piece : {4u, 2u, 1u}) for (; size - done >= piece; done += piece) {
            const Mem to = at(EAX, i32(done)), from = at(ECX, i32(done));
            if (zero) {
                if (piece == 4) a.storeImm(to, 0);
                else {
                    a.movImm(EDX, 0);
                    if (piece == 2) a.store16(to, EDX);
                    else a.store8(to, EDX);
                }
                continue;
            }
            if (piece == 4) { a.load(EDX, from); a.store(to, EDX); }
            else if (piece == 2) { a.load16(EDX, from, false); a.store16(to, EDX); }
            else { a.load8(EDX, from, false); a.store8(to, EDX); }
        }
    }

    void copyStruct(const Ins* ins) {
        Class* const cls = static_cast<Class*>(ins->ref);
        line(ins->il);
        word(EAX, ins->in[0]);
        word(ECX, ins->in[1]);
        bytes(sizeOf(&cls->type), false);
        // The frames are looked through as they are.
        if (!cls->hasPointers || ins->in[0]->op == Op::SlotAddr) return;
        give(0, ins->in[0]);
        symbol(EAX, SymKind::ClassPtr, cls, 0);
        a.store(at(ESP, 4), EAX);
        ours(help::shadeCopied);
    }

    // What the old value was comes out in eax, with zeroes above what was read.
    void atomic(const Ins* ins) {
        const u32 size = memorySize(ins->mem);
        line(ins->il);
        word(ECX, ins->in[0]);
        if (size == 8) {
            a.testByte(at(ECX), 0);      // null is to fault here, not in a function of ours
            a.store(at(ESP), ECX);
            giveWhole(1, ins->in[1]);
            if (ins->op == Op::AtomicCompare) {
                giveWhole(3, ins->in[2]);
                ours(x86help::compareExchange);
            } else if (ins->op == Op::AtomicAdd) {
                ours(x86help::add);
            } else {
                ours(x86help::exchange);
            }
            return resultPair(ins);
        }
        if (ins->op == Op::AtomicCompare) {
            word(EDX, ins->in[1]);
            word(EAX, ins->in[2]);
            a.cmpxchg(at(ECX), EDX, size);
        } else {
            word(EAX, ins->in[1]);
            if (ins->op == Op::AtomicAdd) a.xadd(at(ECX), EAX, size);
            else a.xchg(at(ECX), EAX, size);
        }
        if (size < 4) a.widen(EAX, EAX, size == 2, false);
        result(ins, EAX);
        if (wide(ins)) {
            a.movImm(EAX, 0);
            result(ins, EAX, 1);
        }
    }

    void initClass(const Ins* ins) {
        const u32 done = newLabel();
        line(ins->il);
        a.byte(0x80);                    // cmp byte [address], Done
        fix(Fix::Whole, SymKind::ClassPtr, ins->ref, i64(offsetof(Class, init)), a.absolute(u8(Alu::Cmp)));
        a.byte(u32(Init::Done));
        goIf(Cc::E, done);
        symbol(EAX, SymKind::ClassPtr, ins->ref, 0);
        a.store(at(ESP), EAX);
        ours(help::init);
        bind(done);
    }

    // The system gives the stack page by page, and wants each to be touched in its turn. Uses eax.
    void grow(u32 by) {
        constexpr u32 PAGE = 4096;
        if (by > PAGE) {
            a.movImm(EAX, by / PAGE);
            const u32 again = newLabel();
            bind(again);
            a.aluImm(Alu::Sub, ESP, PAGE);
            a.testMem(at(ESP), EAX);
            a.aluImm(Alu::Sub, EAX, 1);
            goIf(Cc::NE, again);
            by %= PAGE;
        }
        if (by) a.aluImm(Alu::Sub, ESP, i32(by));
        a.testMem(at(ESP), EAX);
    }

    void allocateOnStack(const Ins* ins) {
        const u32 again = newLabel(), done = newLabel();
        line(ins->il);
        word(EAX, ins->in[0]);
        a.aluImm(Alu::Add, EAX, 15);
        a.aluImm(Alu::And, EAX, -16);
        a.aluImm(Alu::Add, ESP, i32(outgoing));
        bind(again);
        a.test(EAX, EAX);
        goIf(Cc::E, done);
        for (int n = 0; n < 4; n++) a.pushByte(0);
        a.aluImm(Alu::Sub, EAX, 16);
        go(again);
        bind(done);
        result(ins, ESP);
        if (wide(ins)) {
            a.movImm(EAX, 0);
            result(ins, EAX, 1);
        }
        grow(outgoing);
        a.store(at(EBP, LOWEST), ESP);
    }

    // ---- Calls

    // Where each argument goes. The functions of the compiler's own calls are told in registers,
    // which on x86 means one after the other.
    static std::vector<u32> offsetsOf(const CallInfo& info, u32& total) {
        std::vector<u32> offsets;
        u32 next = 0;
        total = info.stack;
        for (const Place& place : info.places) {
            const u32 size = place.size ? u32(alignUp(place.size, 4)) : memorySize(place.mem) == 8 ? 8 : 4;
            const u32 offset = place.where == Place::Stack ? place.offset : next;
            offsets.push_back(offset);
            next += size;
            total = std::max(total, offset + size);
        }
        return offsets;
    }

    void call(const Ins* ins) {
        const CallInfo& info = *ins->call;
        u32 total;
        const std::vector<u32> offsets = offsetsOf(info, total);
        line(ins->il);
        for (size_t n = 0; n < ins->list->size(); n++) {
            const Ins* const value = (*ins->list)[n];
            const Place& place = info.places[n];
            const i32 to = i32(offsets[n]);
            if (place.size) {
                word(ECX, value);
                a.lea(EAX, at(ESP, to));
                bytes(place.size, false);
                continue;
            }
            word(EAX, value);
            a.store(at(ESP, to), EAX);
            if (memorySize(place.mem) == 8) {
                word(EAX, value, 1);
                a.store(at(ESP, to + 4), EAX);
            }
        }
        const i32 self = offsets.empty() ? 0 : i32(offsets[0]);
        switch (info.how) {
            case CallInfo::Direct: callTo(SymKind::Entry, info.method); break;
            case CallInfo::Help: callTo(SymKind::Raw, veneer(info.help)); break;
            case CallInfo::Virtual:
                c.asked.push_back(info.method);
                a.load(EAX, at(ESP, self));
                a.load(EAX, at(EAX));
                a.load(EAX, at(EAX, i32(offsetof(VTable, slots) + info.method->slot * sizeof(void*))));
                a.callReg(EAX);
                break;
            case CallInfo::Interface:
                c.asked.push_back(info.method);
                a.load(EAX, at(ESP, self));
                a.load(ECX, at(EAX));
                a.load(ECX, at(ECX, (i32(interfaceSlot(info.method)) - INTERFACE_SLOTS) * i32(sizeof(void*))));
                symbol(EAX, SymKind::MethodPtr, info.method, 0);
                a.callReg(ECX);
                break;
            default:
                word(EAX, ins->in[0]);
                a.callReg(EAX);
                // What it pops of the arguments is its own affair.
                a.load(ESP, at(EBP, LOWEST));
                break;
        }
        for (size_t n = 0; n < info.results.size(); n++) {
            const Ins* const value = info.results[n];
            const Mem to = at(EBP, homeOf(value));
            if (isFloat(value->kind)) {
                a.fstp(value->kind == K::F64, to);
            } else if (value->op == Op::Result) {
                result(value, info.resultPlaces[n].number ? EDX : EAX);
                if (wide(value)) a.storeImm(at(EBP, to.disp + 4), 0);
            } else {
                resultPair(value);
            }
        }
    }

    void leaveMethod(const Ins* ins) {
        const Passed& passed = c.shape->result;
        for (size_t n = 0; n < ins->list->size(); n++) {
            const Ins* const value = (*ins->list)[n];
            if (isFloat(value->kind)) {
                const bool isWide = value->kind == K::F64;
                if (value->op == Op::Const) {
                    a.fld(isWide, inMemory(value));
                } else {
                    a.fld(isWide, at(EBP, homeOf(value)));
                }
            } else if (ins->call->places[n].number) {
                word(EDX, value);
            } else {
                word(EAX, value);
                if (value->kind == K::I64 && memorySize(ins->call->places[n].mem) == 8) word(EDX, value, 1);
            }
        }
        // Who gave the place for a large result gets it back, as C++ expects.
        if (passed.how == Passed::Address) a.load(EAX, at(EBP, i32(8 + passed.parts[0].offset)));
        a.mov(ESP, EBP);
        a.pop(EBP);
        a.ret();
    }

    // ---- The instructions

    void jumpTo(const Block* to, const Block* next) {
        if (to != next) go(u32(to->order));
    }

    void one(const Ins* ins, const Block* next) {
        const Ins* const x = ins->in[0];
        switch (ins->op) {
            case Op::Nop: if (x && ins->kind != K::None) copy(ins, x); break;
            case Op::Const: case Op::Sym: case Op::SlotAddr: case Op::Result: break;
            case Op::Param:
                if (!isThread(ins)) break;
                ours(help::currentThread);
                result(ins, EAX);
                if (wide(ins)) {
                    a.movImm(EAX, 0);
                    result(ins, EAX, 1);
                }
                break;
            case Op::Add: case Op::Sub: case Op::And: case Op::Or: case Op::Xor: binary(ins); resultPair(ins); break;
            case Op::Mul: multiply(ins); break;
            case Op::Div: case Op::DivU: case Op::Rem: case Op::RemU: divide(ins); break;
            case Op::Shl: case Op::Shr: case Op::ShrU: shiftBy(ins); break;
            case Op::Neg:
                word(EAX, x);
                if (wide(ins)) {
                    word(EDX, x, 1);
                    a.unary(Unary::Neg, EAX);
                    a.aluImm(Alu::Adc, EDX, 0);
                    a.unary(Unary::Neg, EDX);
                } else {
                    a.unary(Unary::Neg, EAX);
                }
                resultPair(ins);
                break;
            case Op::Not:
                word(EAX, x);
                a.unary(Unary::Not, EAX);
                if (wide(ins)) {
                    word(EDX, x, 1);
                    a.unary(Unary::Not, EDX);
                }
                resultPair(ins);
                break;
            case Op::MulHigh:
                if (wide(ins)) {
                    giveWhole(0, x);
                    giveWhole(2, ins->in[1]);
                    ours(x86help::mulHigh);
                    resultPair(ins);
                } else {
                    word(EAX, x);
                    word(ECX, ins->in[1]);
                    a.unary(Unary::Imul, ECX);
                    result(ins, EDX);
                }
                break;
            case Op::AddOvf: case Op::SubOvf: case Op::MulOvf: case Op::AddOvfU: case Op::SubOvfU: case Op::MulOvfU: overflow(ins); break;
            case Op::Sext8: case Op::Sext16: case Op::Zext8: case Op::Zext16:
                word(EAX, x);
                a.widen(EAX, EAX, ins->op == Op::Sext16 || ins->op == Op::Zext16, ins->op == Op::Sext8 || ins->op == Op::Sext16);
                if (wide(ins)) {
                    if (ins->op == Op::Sext8 || ins->op == Op::Sext16) a.cdq();
                    else a.movImm(EDX, 0);
                }
                resultPair(ins);
                break;
            case Op::Sext32: word(EAX, x); a.cdq(); resultPair(ins); break;
            case Op::Zext32: case Op::Trunc: word(EAX, x); a.movImm(EDX, 0); resultPair(ins); break;
            case Op::IntToF: case Op::UIntToF: toReal(ins); break;
            case Op::FToInt: case Op::FToUInt: toWhole(ins); break;
            case Op::FToF:
                real(XMM0, x);
                if (x->kind != ins->kind) a.realToReal(wide(ins), XMM0, XMM0);
                resultReal(ins, XMM0);
                break;
            case Op::Bits: copy(ins, x); break;
            case Op::FAdd: realBinary(ins, Sse::Add); break;
            case Op::FSub: realBinary(ins, Sse::Sub); break;
            case Op::FMul: realBinary(ins, Sse::Mul); break;
            case Op::FDiv: realBinary(ins, Sse::Div); break;
            case Op::FSqrt:
                real(XMM0, x);
                a.real(Sse::Sqrt, wide(ins), XMM0, XMM0);
                resultReal(ins, XMM0);
                break;
            case Op::FNeg: case Op::FAbs: signBit(ins); break;
            case Op::FFloor: realFunction(ins, x86help::floorD, x86help::floorF); break;
            case Op::FCeil: realFunction(ins, x86help::ceilD, x86help::ceilF); break;
            case Op::FTrunc: realFunction(ins, x86help::truncD, x86help::truncF); break;
            case Op::FRound: realFunction(ins, x86help::roundD, x86help::roundF); break;
            case Op::FMin: realFunction(ins, x86help::minD, x86help::minF); break;
            case Op::FMax: realFunction(ins, x86help::maxD, x86help::maxF); break;
            case Op::FMadd: realFunction(ins, x86help::fmaD, x86help::fmaF); break;
            case Op::Cmp: {
                const Cc cc = compare(ins);
                a.set(cc, EAX);
                a.widen(EAX, EAX, false, false);
                result(ins, EAX);
                break;
            }
            case Op::Select: {
                const u32 other = newLabel(), done = newLabel();
                const Cc cc = test(x);
                goIf(Cc(u8(cc) ^ 1), other);
                copy(ins, ins->in[1]);
                go(done);
                bind(other);
                copy(ins, ins->in[2]);
                bind(done);
                break;
            }
            case Op::Check: {
                line(ins->il);
                const Cc cc = compare(ins);
                goIf(cc, exitTo(ins->exit, ins->il));
                break;
            }
            case Op::Load: load(ins); break;
            case Op::Store: case Op::StoreRef: store(ins); break;
            case Op::Copy: copyStruct(ins); break;
            case Op::Zero:
                line(ins->il);
                word(EAX, x);
                bytes(u32(ins->imm), true);
                break;
            case Op::NullCheck:
                line(ins->il);
                word(ECX, x);
                a.testByte(at(ECX), 0);
                break;
            case Op::Fence: a.mfence(); break;
            case Op::AtomicExchange: case Op::AtomicCompare: case Op::AtomicAdd: atomic(ins); break;
            case Op::New:
                line(ins->il);
                symbol(EAX, SymKind::Table, ins->ref, 0);
                a.store(at(ESP), EAX);
                ours(x86help::allocate);
                result(ins, EAX);
                if (wide(ins)) {
                    a.movImm(EAX, 0);
                    result(ins, EAX, 1);
                }
                break;
            case Op::InitClass: initClass(ins); break;
            case Op::LocAlloc: allocateOnStack(ins); break;
            case Op::Call: call(ins); break;
            case Op::HandlerEntry: {
                // The exception comes in eax. What is called, rather than gone on in, puts its way
                // back aside, and the stack is as the caller of the handler left it.
                const Handler* const handler = static_cast<Handler*>(ins->ref);
                if (handler->clause.kind == CLAUSE_FINALLY || handler->clause.kind == CLAUSE_FAULT || block->isFilter) a.popMem(at(EBP, slotAt(handler->back)));
                if (ins->kind == K::None) break;
                result(ins, EAX);
                if (wide(ins)) a.storeImm(at(EBP, homeOf(ins) + 4), 0);
                break;
            }
            case Op::Jump: case Op::EnterTry: jumpTo(block->after[0], next); break;
            case Op::Branch: {
                const Block *const yes = block->after[0], *const no = block->after[1];
                if (yes == no) { jumpTo(yes, next); break; }
                const Cc cc = test(x);
                if (yes == next) {
                    goIf(Cc(u8(cc) ^ 1), u32(no->order));
                } else {
                    goIf(cc, u32(yes->order));
                    jumpTo(no, next);
                }
                break;
            }
            case Op::Switch: {
                const u32 count = u32(ins->imm);
                word(EAX, x);
                a.aluImm(Alu::Cmp, EAX, i32(count));
                goIf(Cc::AE, u32(block->after[count]->order));
                // The code does not know where it will lie, so the table tells distances from here.
                a.byte(0xE8);            // call the next instruction
                a.word32(0);
                const u32 from = a.here();
                a.pop(ECX);
                a.byte(0x03);            // add ecx, [ecx + eax*4 + the way to the table]
                a.byte(0x8C);
                a.byte(0x81);
                const u32 way = a.here();
                a.word32(0);
                a.jmpReg(ECX);
                const u32 table = a.here();
                a.patch32(way, table - from);
                for (u32 n = 0; n < count; n++) {
                    tables.push_back({a.here(), from, u32(block->after[n]->order)});
                    a.word32(0);
                }
                break;
            }
            case Op::Return: line(ins->il); leaveMethod(ins); break;
            case Op::CallFinally: {
                const Handler* const handler = static_cast<Handler*>(ins->ref);
                line(ins->il);
                jumps.push_back({a.call(), u32(handler->entry->order)});
                if (ins->alias) jumpTo(static_cast<const Block*>(ins->alias), next);
                else a.int3();
                break;
            }
            case Op::EndFinally: case Op::EndFilter: {
                const Handler* const handler = static_cast<Handler*>(ins->ref);
                if (ins->op == Op::EndFilter) word(EAX, x);
                a.pushMem(at(EBP, slotAt(handler->back)));
                a.ret();
                break;
            }
            case Op::Unreachable: a.int3(); break;
            default: c.failure = format("an instruction that cannot be written: %d", int(ins->op)); break;
        }
    }

    // ---- The frame

    u32 deeper(u32 size) {
        depth = u32(alignUp(depth + size, size < 8 ? 4 : 8));
        return depth;
    }
    void placeSlot(Slot* slot) {
        if (slot && slot->offset == -1) slot->offset = -i32(deeper(u32(alignUp(slot->size, 8))));
    }

    // Gives every value its place. One that a single block uses hands it on after the last time.
    void place() {
        std::unordered_set<const Ins*> shared;
        std::unordered_map<const Ins*, const Ins*> last;
        for (Block* const each : c.blocks) for (Ins* ins = each->first; ins; ins = ins->after) {
            ins->position = 0;
            if (ins->op == Op::SlotAddr) placeSlot(static_cast<Slot*>(ins->ref));
            eachInput(ins, [&](Ins*& input) {
                // What was never put into a block is made where it is used.
                if (input->op == Op::SlotAddr) placeSlot(static_cast<Slot*>(input->ref));
                if (input->block != ins->block) shared.insert(input);
                else last[input] = ins;
            });
            if (ins->op == Op::Call) {
                u32 total;
                offsetsOf(*ins->call, total);
                outgoing = std::max(outgoing, u32(alignUp(total, 4)));
            }
        }
        for (const Handler* const handler : c.handlers) if (handler->entry || handler->filter) placeSlot(handler->back);

        std::vector<i32> spare[2];       // of 4 and of 8 bytes
        const auto give = [&](Ins* ins) {
            if (ins->position || !needsSlot(ins)) return;
            std::vector<i32>& free = spare[wide(ins)];
            if (!shared.count(ins) && !free.empty()) {
                ins->position = free.back();
                free.pop_back();
            } else {
                ins->position = -i32(deeper(wide(ins) ? 8 : 4));
            }
        };
        std::unordered_set<const Ins*> back;
        const auto takeBack = [&](const Ins* ins) {
            if (ins->position && !shared.count(ins) && back.insert(ins).second) spare[wide(ins)].push_back(ins->position);
        };
        for (Block* const each : c.blocks) for (Ins* ins = each->first; ins; ins = ins->after) {
            give(ins);
            // The results of a call are written by the call itself.
            if (ins->op == Op::Call) for (Ins* const value : ins->call->results) give(value);
            eachInput(ins, [&](Ins*& input) {
                const auto found = last.find(input);
                if (found != last.end() && found->second == ins) takeBack(input);
            });
            if (ins->op == Op::Call) {
                for (Ins* const value : ins->call->results) if (!last.count(value)) takeBack(value);
            } else if (ins->op != Op::Result && !last.count(ins)) {
                takeBack(ins);
            }
        }
        frame = u32(alignUp(depth + outgoing, 8));
    }

    void begin() {
        a.push(EBP);
        a.mov(EBP, ESP);
        grow(frame);
        a.store(at(EBP, LOWEST), ESP);
    }

    // ---- The blocks

    Code* run() {
        place();
        labels.assign(c.blocks.size(), ~0u);
        begin();
        for (size_t b = 0; b < c.blocks.size(); b++) {
            block = c.blocks[b];
            const Block* const next = b + 1 < c.blocks.size() ? c.blocks[b + 1] : nullptr;
            const u32 start = a.here();
            bind(u32(b));
            if (!block->arriving.empty() || !block->leaving.empty()) c.failure = "moves between blocks are not for x86";
            for (const Ins* ins = block->first; ins && c.failure.empty(); ins = ins->after) one(ins, next);
            if (!c.failure.empty()) return nullptr;
            if (runs.empty() || runs.back().region != block->region) runs.push_back({start, a.here(), block->region});
            else runs.back().end = a.here();
        }
        for (const Way& way : ways) {
            const u32 start = a.here();
            bind(way.label);
            line(way.il);
            void* const to[] = {stubs.throwIndex, stubs.throwNull, stubs.throwDivide, stubs.throwOverflow, stubs.throwOverflow};
            callTo(SymKind::Raw, to[int(way.exit)]);
            a.int3();
            runs.push_back({start, a.here(), way.region});
        }
        for (const Jump& jump : jumps) {
            if (labels[jump.label] == ~0u) fatal("a jump to nowhere in %s", nameOf(c.method).c_str());
            a.patch32(jump.at, labels[jump.label] - (jump.at + 4));
        }
        for (const Table& table : tables) a.patch32(table.at, labels[table.label] - table.from);
        return finish();
    }

    Code* finish() {
        while (a.here() % 4) a.int3();
        auto* const code = new Code();
        code->method = c.method;
        code->size = a.here();
        code->frame = frame;
        code->outgoing = outgoing;
        code->stackSlot = c.usesStack ? -LOWEST : -1;
        std::vector<Guarded> guarded;
        for (size_t r = c.regions.size(); r-- > 0;) {
            const Region& region = c.regions[r];
            for (const int index : region.clauses) {
                const Handler& handler = *c.handlers[size_t(index)];
                if (!handler.entry) continue;
                for (size_t n = 0; n < runs.size(); n++) {
                    const auto within = [&](i32 number) {
                        for (; number >= 0; number = c.regions[size_t(number)].parent) if (number == i32(r)) return true;
                        return false;
                    };
                    if (!within(runs[n].region)) continue;
                    Guarded one{};
                    one.start = runs[n].start;
                    while (n + 1 < runs.size() && within(runs[n + 1].region) && runs[n + 1].start == runs[n].end) n++;
                    one.end = runs[n].end;
                    one.handler = labels[size_t(handler.entry->order)];
                    one.filter = handler.filter ? labels[size_t(handler.filter->order)] : 0;
                    one.kind = u8(handler.clause.kind);
                    one.type = handler.type;
                    one.ilTry = handler.clause.tryStart;
                    one.ilHandler = handler.clause.handlerStart;
                    one.ilHandlerEnd = handler.clause.handlerEnd;
                    guarded.push_back(one);
                }
            }
        }
        code->guarded = c.arena.copy(guarded);
        code->lines = c.arena.copy(lines);
        c.words.assign(a.bytes.size() / 4, 0);
        memcpy(c.words.data(), a.bytes.data(), a.bytes.size());
        return code;
    }
};

} // namespace

// A variable that is written once, with a number, is that number wherever the writing comes first.
// What an inlined function gives comes through such a variable, and a test of it is then settled.
static bool settleNumbers(Compiler& c) {
    struct Use { Ins* store = nullptr; std::vector<Ins*> loads; bool other = false; };
    std::unordered_map<const Slot*, Use> uses;
    std::unordered_set<const Ins*> earlier;      // loads ahead of the write in its own block
    for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) {
        eachInput(ins, [&](Ins*& input) {
            if (input->op != Op::SlotAddr) return;
            const Slot* const slot = static_cast<const Slot*>(input->ref);
            Use& use = uses[slot];
            const bool whole = &input == &ins->in[0] && !input->imm && !ins->imm && !ins->in[1];
            if (whole && ins->op == Op::Load) use.loads.push_back(ins);
            else if (whole && ins->op == Op::Store && !use.store) use.store = ins;
            else use.other = true;
        });
    }
    bool any = false;
    for (auto& [slot, use] : uses) {
        if (slot->exposed || use.other || !use.store) continue;
        Ins* const value = use.store->in[2];
        if (!value || value->op != Op::Const || isFloat(value->kind)) continue;
        for (const Ins* ins = use.store->block->first; ins && ins != use.store; ins = ins->after) earlier.insert(ins);
        for (Ins* const load : use.loads) {
            const Block* at = load->block;
            while (at != use.store->block && at->idom && at->idom != at) at = at->idom;
            if (at != use.store->block || earlier.count(load) || load->mem != use.store->mem || load->kind != value->kind) continue;
            const i64 number = value->imm;
            load->op = Op::Const;
            load->imm = load->mem == M::I8 ? i8(number) : load->mem == M::U8 ? u8(number) : load->mem == M::I16 ? i16(number) : load->mem == M::U16 ? u16(number) : number;
            load->in[0] = nullptr;
            load->flags = 0;
            load->alias = nullptr;
            any = true;
        }
    }
    return any;
}

// The same passes over the IR as for ARM64, but for promote(): without them code behind a test whose
// answer is known stays, and with it what it names, which the check before a game then asks for.
Code* generate(Compiler& compiler) {
    // A number can come through one inlined function after another.
    for (int n = 0; n < 8 && settleNumbers(compiler); n++) compiler.optimize();
    compiler.optimize();
    return compiler.failure.empty() ? compiler.emit() : nullptr;
}

Code* Compiler::emit() { return Emitter{*this}.run(); }

} // namespace clr
#endif
