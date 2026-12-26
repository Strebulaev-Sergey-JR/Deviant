// Fits the values to what single instructions of the processor can do.
#include "a64.h"
#include "helpers.h"
#include "ir.h"

namespace clr {

namespace {

struct Lowering {
    Compiler& c;

    static bool isConst(const Ins* ins) { return ins && ins->op == Op::Const; }
    void contain(Ins*& input) {
        // One that others hold in a register is copied for this use.
        if (input->uses > 1) {
            Ins* const own = c.make(input->op, input->kind);
            const u32 id = own->id;
            Ins *const before = input->before, *const after = input->after;
            Block* const block = input->block;
            *own = *input;
            own->id = id;
            own->before = before;
            own->after = after;
            own->block = block;
            c.insertAfter(input, own);
            own->uses = 1;
            input->uses--;
            for (Ins* const deeper : own->in) if (deeper) deeper->uses++;
            input = own;
        }
        input->flags |= CONTAINED;
    }
    Ins* before(Ins* place, Op op, K kind, Ins* a, Ins* b = nullptr) {
        Ins* const ins = c.make(op, kind, a, b);
        c.insertBefore(place, ins);
        if (a) a->uses++;
        if (b) b->uses++;
        return ins;
    }
    Ins* number(Ins* place, K kind, i64 value) {
        Ins* const ins = c.constant(kind, value);
        c.insertBefore(place, ins);
        return ins;
    }
    void become(Ins* ins, Op op, Ins* a, Ins* b) {
        for (Ins* const input : {a, b}) if (input) input->uses++;
        for (Ins* const input : ins->in) if (input) input->uses--;
        ins->op = op;
        ins->in[0] = a;
        ins->in[1] = b;
        ins->in[2] = nullptr;
    }

    // Dividing by a known number is multiplying by what one would be divided into (Granlund and
    // Montgomery), which takes a third of the time.
    void divide(Ins* ins) {
        if (!isConst(ins->in[1])) return;
        const bool rest = ins->op == Op::Rem || ins->op == Op::RemU;
        const bool isSigned = ins->op == Op::Div || ins->op == Op::Rem;
        const i64 by = ins->in[1]->imm;
        Ins *const n = ins->in[0], *const divisor = ins->in[1];
        const int bits = ins->kind == K::I64 ? 64 : 32;
        if (by == 0 || by == 1 || by == -1) return;
        // The last step takes the place of the division, or of the subtraction that gives the rest.
        const auto finish = [&](Op op, Ins* a, Ins* b) {
            if (!rest) return become(ins, op, a, b);
            Ins* const quotient = before(ins, op, ins->kind, a, b);
            become(ins, Op::Sub, n, before(ins, Op::Mul, ins->kind, quotient, divisor));
        };
        if (isSigned && by > 0 && !(by & (by - 1))) {
            // Rounds towards zero, so negative ones get a push up first.
            const int k = __builtin_ctzll(u64(by));
            Ins* const sign = before(ins, Op::Shr, ins->kind, n, number(ins, ins->kind, bits - 1));
            Ins* const push = before(ins, Op::ShrU, ins->kind, sign, number(ins, ins->kind, bits - k));
            finish(Op::Shr, before(ins, Op::Add, ins->kind, n, push), number(ins, ins->kind, k));
        } else if (ins->kind == K::I32 && isSigned) {
            const u32 d = by < 0 ? 0 - u32(by) : u32(by);
            int shift = 0;
            u64 magic = 0;
            for (;; shift++) {
                const u64 power = 1ull << (32 + shift);
                magic = power / d + 1;
                // Right for all numbers when what is too much stays small enough.
                if (magic * d - power <= 1ull << (shift + 1)) break;
            }
            Ins* const wide = before(ins, Op::Mul, K::I64, before(ins, Op::Sext32, K::I64, n), number(ins, K::I64, i64(magic)));
            Ins* const high = before(ins, Op::Trunc, K::I32, before(ins, Op::Shr, K::I64, wide, number(ins, K::I64, 32 + shift)));
            Ins* const sign = before(ins, Op::ShrU, K::I32, n, number(ins, K::I32, 31));
            if (by > 0) finish(Op::Add, high, sign);
            else finish(Op::Neg, before(ins, Op::Add, K::I32, high, sign), nullptr);
        }
    }

    static u32 sizeShift(M mem) { return u32(__builtin_ctz(memorySize(mem))); }

    void address(Ins* ins) {
        const u32 size = sizeShift(ins->mem);
        const bool ordered = (ins->flags & ORDERED) || ins->op == Op::StoreRef;
        if (!ins->in[1]) {
            while (ins->in[0]->op == Op::Add && isConst(ins->in[0]->in[1]) && !(ins->in[0]->flags & CONTAINED)) {
                const i64 sum = ins->imm + ins->in[0]->in[1]->imm;
                if (!Asm::fitsAny(size, sum)) break;
                Ins* const base = ins->in[0]->in[0];
                base->uses++;
                ins->in[0]->uses--;
                ins->in[0] = base;
                ins->imm = sum;
            }
        }
        if (ins->in[0]->op == Op::SlotAddr && !ins->in[1]) contain(ins->in[0]);
        else if (ins->in[0]->op == Op::Sym && !ins->in[1] && !ordered && near(ins->in[0]->sym) && !((ins->in[0]->imm + ins->imm) & ((1 << size) - 1))) contain(ins->in[0]);
    }
    static bool near(SymKind kind) { return kind == SymKind::Statics; }

    void block(Block* block) {
        for (Ins *ins = block->first, *next; ins; ins = next) {
            next = ins->after;
            if (ins->flags & CONTAINED) continue;
            u32 field;
            switch (ins->op) {
                case Op::Div: case Op::DivU: case Op::Rem: case Op::RemU: {
                    Ins* const start = ins->before;
                    const Op was = ins->op;
                    divide(ins);
                    if (ins->op == was) break;
                    // What was put in front is looked at as well.
                    next = start ? start->after : block->first;
                    continue;
                }
                default: break;
            }
            switch (ins->op) {
                case Op::Add: case Op::Sub: {
                    if (isConst(ins->in[1])) { if (fitsAdd(ins->in[1]->imm)) contain(ins->in[1]); break; }
                    if (ins->op == Op::Add && ins->in[0]->op == Op::Shl) std::swap(ins->in[0], ins->in[1]);
                    if (ins->op == Op::Add && ins->in[0]->op == Op::Mul && ins->in[1]->op != Op::Mul) std::swap(ins->in[0], ins->in[1]);
                    Ins* const other = ins->in[1];
                    if (other->uses != 1 || other->kind != ins->kind || other == ins->in[0] || (other->flags & CONTAINED)) break;
                    if (other->op == Op::Shl && isConst(other->in[1])) { if (!(other->in[1]->flags & CONTAINED)) contain(other->in[1]); contain(ins->in[1]); }
                    else if (other->op == Op::Mul && !isConst(other->in[1])) contain(ins->in[1]);
                    else if (other->op == Op::Zext32 || other->op == Op::Sext32) contain(ins->in[1]);
                    break;
                }
                case Op::And: case Op::Or: case Op::Xor:
                    if (isConst(ins->in[1]) && bitPattern(u64(ins->in[1]->imm), ins->kind == K::I64, field)) contain(ins->in[1]);
                    break;
                case Op::Shl: case Op::Shr: case Op::ShrU:
                    if (isConst(ins->in[1])) contain(ins->in[1]);
                    break;
                case Op::Cmp: case Op::Check: {
                    Ins*& right = ins->in[1];
                    if (!isConst(right) || (right->flags & CONTAINED)) break;
                    if (isFloat(right->kind) ? right->imm == 0 : fitsAdd(right->imm)) contain(right);
                    break;
                }
                case Op::Load: case Op::Store: case Op::StoreRef:
                    address(ins);
                    if ((ins->op == Op::Store || ins->op == Op::StoreRef) && isConst(ins->in[2]) && ins->in[2]->imm == 0) contain(ins->in[2]);
                    break;
                case Op::Copy: case Op::Zero: {
                    const u32 size = ins->op == Op::Copy ? sizeOf(&static_cast<Class*>(ins->ref)->type) : u32(ins->imm);
                    if (size > 128) { byCall(ins, size); break; }
                    if (ins->in[0]->op == Op::SlotAddr) contain(ins->in[0]);
                    if (ins->in[1] && ins->in[1]->op == Op::SlotAddr) contain(ins->in[1]);
                    break;
                }
                default: break;
            }
        }
    }

    void byCall(Ins* ins, u32 size) {
        CallInfo* const info = c.newCall();
        info->how = CallInfo::Help;
        std::vector<Ins*>* const list = c.newList();
        list->push_back(ins->in[0]);
        Ins* const cls = c.make(Op::Sym, K::I64);
        cls->sym = SymKind::ClassPtr;
        cls->ref = ins->ref;
        cls->uses = 1;
        if (ins->op == Op::Copy) {
            info->help = reinterpret_cast<void*>(help::copyStruct);
            list->push_back(ins->in[1]);
            c.insertBefore(ins, cls);
            list->push_back(cls);
        } else {
            info->help = reinterpret_cast<void*>(help::fill);
            Ins* const zero = number(ins, K::I32, 0);
            Ins* const count = number(ins, K::I64, size);
            zero->uses = count->uses = 1;
            list->push_back(zero);
            list->push_back(count);
        }
        for (u8 n = 0; n < 3; n++) info->places.push_back({Place::Integer, n, M::I64, 0, 0});
        ins->op = Op::Call;
        ins->ref = nullptr;
        ins->imm = 0;
        ins->call = info;
        ins->list = list;
        ins->in[0] = ins->in[1] = nullptr;
    }

    void run() {
        const auto count = [&] {
            for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) ins->uses = 0;
            for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) eachInput(ins, [&](Ins*& input) { input->uses++; });
        };
        count();
        for (Block* const at : c.blocks) block(at);
        // A comparison that only decides where to go, or what to take, is made there.
        count();
        std::unordered_map<Ins*, u32> deciding;
        for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after)
            if ((ins->op == Op::Branch || ins->op == Op::Select) && ins->in[0]->op == Op::Cmp) deciding[ins->in[0]]++;
        for (const auto& [test, times] : deciding) if (test->uses == times) test->flags |= CONTAINED;
        for (bool changed = true; changed;) {
            changed = false;
            for (Block* const block : c.blocks) for (Ins *ins = block->last, *next; ins; ins = next) {
                next = ins->before;
                const bool idle = !ins->uses && (isPure(ins) || (ins->op == Op::Load && !(ins->flags & (MAY_BE_NULL | ORDERED))));
                if (!idle) continue;
                eachInput(ins, [&](Ins*& input) { input->uses--; });
                c.remove(ins);
                changed = true;
            }
        }
    }
};

} // namespace

void Compiler::lower() { Lowering{*this}.run(); }

} // namespace clr
