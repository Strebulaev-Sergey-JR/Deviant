#include "ir.h"

#include "allocate.h"

#include <cmath>

namespace clr {

// The number of a text says which one it is, and that of a type object whether it is by reference.
static bool movable(SymKind kind) { return kind != SymKind::Text && kind != SymKind::TypeObject && kind != SymKind::TypePtr && kind != SymKind::Entry; }

Cond opposite(Cond cond) {
    static constexpr Cond other[] = {Cond::Ne, Cond::Eq, Cond::Ge, Cond::Gt, Cond::Le, Cond::Lt, Cond::GeU, Cond::GtU, Cond::LeU, Cond::LtU,
        Cond::FNe, Cond::FEq, Cond::FGeU, Cond::FGtU, Cond::FLeU, Cond::FLtU, Cond::FGe, Cond::FGt, Cond::FLe, Cond::FLt};
    return other[int(cond)];
}
Cond swapped(Cond cond) {
    static constexpr Cond other[] = {Cond::Eq, Cond::Ne, Cond::Gt, Cond::Ge, Cond::Lt, Cond::Le, Cond::GtU, Cond::GeU, Cond::LtU, Cond::LeU,
        Cond::FEq, Cond::FNe, Cond::FGt, Cond::FGe, Cond::FLt, Cond::FLe, Cond::FGtU, Cond::FGeU, Cond::FLtU, Cond::FLeU};
    return other[int(cond)];
}

Compiler::~Compiler() {
    for (auto* list : lists) delete list;
    for (auto* call : calls) delete call;
    for (auto* block : blocks) delete block;
    for (auto* slot : slots) delete slot;
    for (auto* handler : handlers) delete handler;
    for (auto* interval : intervals) delete interval;
}

Block* Compiler::newBlock() {
    auto* const block = new Block();
    block->id = u32(blocks.size());
    blocks.push_back(block);
    return block;
}
Slot* Compiler::newSlot(u32 size, u32 align, Type* type) {
    auto* const slot = new Slot();
    slot->size = u32(alignUp(size ? size : 1, 8));
    slot->align = align < 8 ? 8 : align;
    slot->type = type;
    slots.push_back(slot);
    return slot;
}
Ins* Compiler::make(Op op, K kind, Ins* a, Ins* b, Ins* c) {
    Ins* const ins = arena.make<Ins>();
    ins->op = op;
    ins->kind = kind;
    ins->in[0] = a;
    ins->in[1] = b;
    ins->in[2] = c;
    ins->id = next++;
    ins->il = il;
    return ins;
}
std::vector<Ins*>* Compiler::newList() { return lists.emplace_back(new std::vector<Ins*>()); }
CallInfo* Compiler::newCall() { return calls.emplace_back(new CallInfo()); }
void Compiler::append(Block* block, Ins* ins) {
    ins->block = block;
    ins->before = block->last;
    ins->after = nullptr;
    (block->last ? block->last->after : block->first) = ins;
    block->last = ins;
}
void Compiler::insertBefore(Ins* place, Ins* ins) {
    ins->block = place->block;
    ins->after = place;
    ins->before = place->before;
    (place->before ? place->before->after : place->block->first) = ins;
    place->before = ins;
}
void Compiler::insertAfter(Ins* place, Ins* ins) {
    if (!place->after) return append(place->block, ins);
    insertBefore(place->after, ins);
}
void Compiler::remove(Ins* ins) {
    (ins->before ? ins->before->after : ins->block->first) = ins->after;
    (ins->after ? ins->after->before : ins->block->last) = ins->before;
    ins->block = nullptr;
    ins->before = ins->after = nullptr;
}
Ins* Compiler::constant(K kind, i64 value) {
    Ins* const ins = make(Op::Const, kind);
    ins->imm = kind == K::I32 ? i64(i32(value)) : kind == K::F32 ? i64(u32(value)) : value;
    return ins;
}
void Compiler::link(Block* from, Block* to) {
    from->after.push_back(to);
    to->before.push_back(from);
}

bool isEnd(const Ins* ins) { return ins->op >= Op::Jump; }
bool isPure(const Ins* ins) {
    switch (ins->op) {
        case Op::Const: case Op::Sym: case Op::SlotAddr: case Op::Cmp: case Op::Select: return true;
        case Op::AddOvf: case Op::SubOvf: case Op::MulOvf: case Op::AddOvfU: case Op::SubOvfU: case Op::MulOvfU: return false;
        default: return ins->op >= Op::Add && ins->op < Op::Cmp;
    }
}

double asDouble(const Ins* constant) {
    if (constant->kind == K::F32) return double(std::bit_cast<float>(u32(constant->imm)));
    return std::bit_cast<double>(constant->imm);
}
i64 bitsOf(K kind, double value) { return kind == K::F32 ? i64(std::bit_cast<u32>(float(value))) : std::bit_cast<i64>(value); }

i64 foldInt(Op op, K kind, i64 a, i64 b, bool* good) {
    *good = true;
    const bool wide = kind == K::I64;
    const u64 x = wide ? u64(a) : u32(a), y = wide ? u64(b) : u32(b);
    const auto done = [&](u64 value) { return wide ? i64(value) : i64(i32(u32(value))); };
    const u32 by = u32(b) & (wide ? 63 : 31);
    switch (op) {
        case Op::Add: return done(x + y);
        case Op::Sub: return done(x - y);
        case Op::Mul: return done(x * y);
        case Op::And: return done(x & y);
        case Op::Or: return done(x | y);
        case Op::Xor: return done(x ^ y);
        case Op::Shl: return done(x << by);
        case Op::Shr: return wide ? a >> by : i64(i32(a) >> by);
        case Op::ShrU: return done(x >> by);
        case Op::DivU: if (y) return done(x / y); break;
        case Op::RemU: if (y) return done(x % y); break;
        case Op::Div: if (y && b != -1) return wide ? a / b : i64(i32(a) / i32(b)); break;
        case Op::Rem: if (y && b != -1) return wide ? a % b : i64(i32(a) % i32(b)); break;
        default: break;
    }
    *good = false;
    return 0;
}

bool compareInt(Cond cond, K kind, i64 a, i64 b) {
    const u64 x = kind == K::I64 ? u64(a) : u32(a), y = kind == K::I64 ? u64(b) : u32(b);
    switch (cond) {
        case Cond::Eq: return x == y;
        case Cond::Ne: return x != y;
        case Cond::Lt: return a < b;
        case Cond::Le: return a <= b;
        case Cond::Gt: return a > b;
        case Cond::Ge: return a >= b;
        case Cond::LtU: return x < y;
        case Cond::LeU: return x <= y;
        case Cond::GtU: return x > y;
        default: return x >= y;
    }
}

static bool compareFloat(Cond cond, double a, double b) {
    const bool strange = a != a || b != b;
    switch (cond) {
        case Cond::FEq: return a == b;
        case Cond::FNe: return a != b;
        case Cond::FLt: return a < b;
        case Cond::FLe: return a <= b;
        case Cond::FGt: return a > b;
        case Cond::FGe: return a >= b;
        case Cond::FLtU: return strange || a < b;
        case Cond::FLeU: return strange || a <= b;
        case Cond::FGtU: return strange || a > b;
        default: return strange || a >= b;
    }
}

Ins* simplify(Compiler& c, Ins* ins) {
    Ins *a = ins->in[0], *b = ins->in[1];
    const auto constant = [](const Ins* x) { return x && x->op == Op::Const; };
    const K kind = ins->kind;
    const auto number = [&](i64 value) { return c.constant(kind, value); };
    switch (ins->op) {
        case Op::Add: case Op::Mul: case Op::And: case Op::Or: case Op::Xor: case Op::Sub: case Op::Shl: case Op::Shr: case Op::ShrU:
        case Op::Div: case Op::DivU: case Op::Rem: case Op::RemU: {
            if (constant(a) && constant(b)) {
                bool good;
                const i64 value = foldInt(ins->op, kind, a->imm, b->imm, &good);
                return good ? number(value) : ins;
            }
            const bool turns = ins->op == Op::Add || ins->op == Op::Mul || ins->op == Op::And || ins->op == Op::Or || ins->op == Op::Xor;
            if (turns && constant(a)) {
                std::swap(ins->in[0], ins->in[1]);
                std::swap(a, b);
            }
            if (a == b && (ins->op == Op::Sub || ins->op == Op::Xor)) return number(0);
            if (a == b && (ins->op == Op::And || ins->op == Op::Or)) return a;
            if (!constant(b)) return ins;
            const i64 by = b->imm;
            const int bits = kind == K::I64 ? 64 : 32;
            if (by == 0 && ins->op != Op::Mul && ins->op != Op::And && ins->op != Op::Div && ins->op != Op::DivU && ins->op != Op::Rem && ins->op != Op::RemU) return a;
            switch (ins->op) {
                case Op::Add:
                    if (a->op == Op::Add && constant(a->in[1])) {
                        ins->in[0] = a->in[0];
                        ins->in[1] = number(a->in[1]->imm + by);
                    } else if (a->op == Op::SlotAddr || (a->op == Op::Sym && movable(a->sym))) {
                        Ins* const moved = c.make(a->op, a->kind);
                        moved->ref = a->ref;
                        moved->sym = a->sym;
                        moved->imm = a->imm + by;
                        moved->flags = a->flags;
                        return moved;
                    }
                    return ins;
                case Op::Sub: ins->op = Op::Add; ins->in[1] = number(-by); return simplify(c, ins);
                case Op::Mul:
                    if (by == 0) return b;
                    if (by == 1) return a;
                    if (by > 0 && !(by & (by - 1))) { ins->op = Op::Shl; ins->in[1] = number(__builtin_ctzll(u64(by))); }
                    return ins;
                case Op::And:
                    if (by == 0) return b;
                    if (by == -1) return a;
                    return ins;
                case Op::Div: case Op::DivU: if (by == 1) return a; if (by == 0) return ins; break;
                default: break;
            }
            if (ins->op == Op::DivU && !(by & (by - 1)) && by) { ins->op = Op::ShrU; ins->in[1] = number(__builtin_ctzll(u64(by) & (bits == 32 ? 0xFFFFFFFFull : ~0ull))); }
            if (ins->op == Op::RemU && !(by & (by - 1)) && by) { ins->op = Op::And; ins->in[1] = number(by - 1); }
            return ins;
        }
        case Op::Neg: return constant(a) ? number(-a->imm) : ins;
        case Op::Not: return constant(a) ? number(~a->imm) : ins;
        case Op::Sext8: case Op::Sext16: case Op::Zext8: case Op::Zext16: {
            if (constant(a)) return number(ins->op == Op::Sext8 ? i8(a->imm) : ins->op == Op::Sext16 ? i16(a->imm) : ins->op == Op::Zext8 ? u8(a->imm) : u16(a->imm));
            const M fits = ins->op == Op::Sext8 ? M::I8 : ins->op == Op::Sext16 ? M::I16 : ins->op == Op::Zext8 ? M::U8 : M::U16;
            if (a->op == Op::Load && a->mem == fits) return a;
            if (a->op == Op::Load && a->mem == M::U8 && (ins->op == Op::Zext16 || ins->op == Op::Sext16)) return a;
            if (a->op == ins->op || (a->op == Op::Zext8 && (ins->op == Op::Zext16 || ins->op == Op::Sext16))) return a;
            if (a->op == Op::Cmp) return a;
            if (a->op == Op::And && constant(a->in[1]) && a->in[1]->imm >= 0 && a->in[1]->imm <= (ins->op == Op::Zext8 ? 255 : ins->op == Op::Zext16 ? 65535 : 127)) return a;
            // Only the lower part matters, so an earlier cut to more of it does nothing.
            if ((a->op == Op::Zext16 || a->op == Op::Sext16) && (ins->op == Op::Zext8 || ins->op == Op::Sext8)) ins->in[0] = a->in[0];
            return ins;
        }
        case Op::Sext32: return constant(a) ? number(i32(a->imm)) : ins;
        case Op::Zext32: return constant(a) ? number(i64(u32(a->imm))) : ins;
        case Op::Trunc:
            if (constant(a)) return number(i32(a->imm));
            if (a->op == Op::Sext32 || a->op == Op::Zext32) return a->in[0];
            return ins;
        case Op::FToF:
            if (a->kind == kind) return a;
            if (constant(a)) return number(bitsOf(kind, asDouble(a)));
            // A float that only went through a double comes out as it was.
            if (kind == K::F32 && a->op == Op::FToF && a->in[0]->kind == K::F32) return a->in[0];
            // And its root is the root of a float.
            if (kind == K::F32 && (a->op == Op::FSqrt || a->op == Op::FAbs || a->op == Op::FNeg || a->op == Op::FFloor || a->op == Op::FCeil || a->op == Op::FTrunc || a->op == Op::FRound) &&
                a->in[0]->op == Op::FToF && a->in[0]->in[0]->kind == K::F32) {
                ins->op = a->op;
                ins->in[0] = a->in[0]->in[0];
                return ins;
            }
            return ins;
        case Op::Bits:
            if (a->kind == kind) return a;
            if (constant(a)) return number(a->imm);
            if (a->op == Op::Bits && a->in[0]->kind == kind) return a->in[0];
            return ins;
        case Op::IntToF: return constant(a) ? number(bitsOf(kind, kind == K::F32 ? double(float(a->imm)) : double(a->imm))) : ins;
        case Op::FNeg: return constant(a) ? number(bitsOf(kind, -asDouble(a))) : ins;
        case Op::FAdd: case Op::FSub: case Op::FMul: case Op::FDiv: {
            if (!constant(a) || !constant(b)) return ins;
            const double x = asDouble(a), y = asDouble(b);
            if (kind == K::F32) {
                const float f = float(x), g = float(y);
                return number(bitsOf(kind, double(ins->op == Op::FAdd ? f + g : ins->op == Op::FSub ? f - g : ins->op == Op::FMul ? f * g : f / g)));
            }
            return number(bitsOf(kind, ins->op == Op::FAdd ? x + y : ins->op == Op::FSub ? x - y : ins->op == Op::FMul ? x * y : x / y));
        }
        case Op::Cmp: {
            if (ins->cond >= Cond::FEq) return constant(a) && constant(b) ? number(compareFloat(ins->cond, asDouble(a), asDouble(b))) : ins;
            if (constant(a) && constant(b)) return number(compareInt(ins->cond, a->kind, a->imm, b->imm));
            if (constant(a)) {
                std::swap(ins->in[0], ins->in[1]);
                std::swap(a, b);
                ins->cond = swapped(ins->cond);
            }
            if (a == b) return number(ins->cond == Cond::Eq || ins->cond == Cond::Le || ins->cond == Cond::Ge || ins->cond == Cond::LeU || ins->cond == Cond::GeU);
            if (constant(b) && b->imm == 0) {
                if ((ins->cond == Cond::Eq || ins->cond == Cond::Ne) && (a->flags & NOT_NULL) && a->kind == K::I64) return number(ins->cond == Cond::Ne);
                // Asking whether a comparison held is the comparison.
                if (a->op == Op::Cmp && (ins->cond == Cond::Ne || ins->cond == Cond::GtU)) return a;
                if (a->op == Op::Cmp && ins->cond == Cond::Eq) {
                    ins->cond = opposite(a->cond);
                    ins->in[0] = a->in[0];
                    ins->in[1] = a->in[1];
                    return ins;
                }
                if (ins->cond == Cond::GtU) ins->cond = Cond::Ne;
                if (ins->cond == Cond::LeU) ins->cond = Cond::Eq;
                if (ins->cond == Cond::LtU) return number(0);
                if (ins->cond == Cond::GeU) return number(1);
            }
            return ins;
        }
        case Op::Select:
            if (constant(a)) return a->imm ? b : ins->in[2];
            return b == ins->in[2] ? b : ins;
        default: return ins;
    }
}

static const char* const names[] = {
    "nop", "const", "sym", "slot", "param", "phi", "add", "sub", "mul", "div", "divu", "rem", "remu", "and", "or", "xor", "shl", "shr", "shru", "neg", "not", "mulhigh",
    "addovf", "subovf", "mulovf", "addovfu", "subovfu", "mulovfu", "sext8", "sext16", "zext8", "zext16", "sext32", "zext32", "trunc",
    "itof", "utof", "ftoi", "ftou", "ftof", "bits", "fadd", "fsub", "fmul", "fdiv", "fneg", "fabs", "fsqrt", "ffloor", "fceil", "ftrunc", "fround", "fmin", "fmax", "fmadd",
    "cmp", "select", "check", "load", "store", "storeref", "copy", "zero", "nullcheck", "fence", "xchg", "cas", "xadd",
    "new", "init", "localloc", "call", "result", "handler", "jump", "branch", "switch", "return", "try", "finally", "endfinally", "endfilter", "unreachable"};

std::string Compiler::print() const {
    std::string out = nameOf(method, true) + "\n";
    static const char* const kinds[] = {"", ".i", ".l", ".f", ".d"};
    for (const Block* block : blocks) {
        out += format("b%u%s region %d:", block->id, block->cold ? " cold" : "", block->region);
        for (const Block* from : block->before) out += format(" <b%u", from->id);
        out += "\n";
        for (const Ins* ins = block->first; ins; ins = ins->after) {
            out += format("  v%u = %s%s", ins->id, names[int(ins->op)], kinds[int(ins->kind)]);
            for (const Ins* input : ins->in) if (input) out += format(" v%u", input->id);
            if (ins->list) for (const Ins* input : *ins->list) out += input ? format(" v%u", input->id) : " -";
            if (ins->imm) out += format(" #%lld", static_cast<long long>(ins->imm));
            if (ins->op == Op::Cmp || ins->op == Op::Branch || ins->op == Op::Check) out += format(" c%d", int(ins->cond));
            if (ins->op == Op::Load || ins->op == Op::Store) out += format(" m%d", int(ins->mem));
            if (ins->flags) out += format(" f%x", ins->flags);
            if (ins->call && ins->call->method) out += " " + nameOf(ins->call->method);
            if (!ins->after) for (const Block* to : block->after) out += format(" ->b%u", to->id);
            out += "\n";
        }
    }
    return out;
}

} // namespace clr
