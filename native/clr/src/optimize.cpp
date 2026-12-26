// Does nothing twice: values that are known already, checks that cannot fail, work that is the same
// on every turn of a loop.
#include <algorithm>
#include <bit>

#include "import.h"

namespace clr {

namespace {

struct Optimizer {
    Compiler& c;
    std::vector<Ins*> replaced;

    // What is known holds in a block and in those it dominates.
    struct Fact { Cond cond; Ins *a, *b; };
    std::vector<Fact> facts;
    std::vector<Ins*> present;       // references that are there
    std::vector<Class*> ready;       // classes whose initializer has run
    // The last one comes first, and is the first to be forgotten again.
    struct Same { u64 key; Ins* ins; i32 next; };
    std::vector<Same> values;
    std::vector<i32> chains;

    struct Memory { Ins* base; Ins* index; i64 imm; u8 shift; M mem; const void* alias; Ins* value; };
    std::vector<Memory> memory;

    explicit Optimizer(Compiler& compiler) : c(compiler), replaced(compiler.next + 256), chains(std::bit_ceil(size_t(compiler.next / 2 + 16)), -1) {}

    Ins* resolve(Ins* ins) {
        while (ins->id < replaced.size() && replaced[ins->id]) ins = replaced[ins->id];
        return ins;
    }
    void replace(Ins* ins, Ins* by) {
        if (replaced.size() <= ins->id) replaced.resize(c.next + 256);
        replaced[ins->id] = by;
    }

    static bool fixed(const Ins* ins) {  // a load that always gives the same
        return ins->op == Op::Load && (ins->alias == &aliasLength || ins->alias == &aliasBounds || ins->alias == &aliasTable) && !(ins->flags & ORDERED);
    }
    static u64 keyOf(const Ins* ins) {
        u64 key = mix(u64(ins->op) | u64(ins->kind) << 8 | u64(ins->cond) << 16 | u64(ins->shift) << 24 | u64(ins->sym) << 32 | (ins->op == Op::Load ? u64(ins->mem) << 40 : 0), u64(ins->imm));
        for (const Ins* const input : ins->in) key = mix(key, input ? input->id : 0);
        return mix(ins->ref, key);
    }
    static bool alike(const Ins* a, const Ins* b) {
        return a->op == b->op && a->kind == b->kind && a->cond == b->cond && a->shift == b->shift && a->sym == b->sym && a->imm == b->imm && a->ref == b->ref &&
            a->in[0] == b->in[0] && a->in[1] == b->in[1] && a->in[2] == b->in[2] && (a->op != Op::Load || (a->mem == b->mem && a->alias == b->alias));
    }

    bool isPresent(const Ins* ins) const { return (ins->flags & NOT_NULL) || std::find(present.begin(), present.end(), ins) != present.end(); }

    // ---- What numbers can be

    bool holds(Cond cond, const Ins* a, const Ins* b) const {
        for (const Fact& fact : facts) {
            if (fact.a == a && fact.b == b && (fact.cond == cond || (fact.cond == Cond::Lt && cond == Cond::Le) || (fact.cond == Cond::Gt && cond == Cond::Ge) || (fact.cond == Cond::Eq && (cond == Cond::Le || cond == Cond::Ge)))) return true;
            if (fact.a == b && fact.b == a && swapped(fact.cond) == cond) return true;
        }
        return false;
    }
    static bool isLength(const Ins* ins) { return ins->op == Op::Load && ins->alias == &aliasLength && ins->mem == M::I32; }

    // On the way to a block a number was seen to be less than another one, so one more is no overflow.
    static bool seenBelow(const Ins* number, const Block* block, const Block* until) {
        for (const Block* at = block; at && at != until->idom; at = at->idom) {
            if (at->before.size() != 1) continue;
            const Block* const from = at->before[0];
            if (from->last->op != Op::Branch || from->after[0] == from->after[1]) continue;
            const Ins* const test = from->last->in[0];
            if (test->op != Op::Cmp) continue;
            Cond cond = from->after[0] == at ? test->cond : opposite(test->cond);
            if (cond >= Cond::FEq) continue;
            if (test->in[1] == number) cond = swapped(cond);
            else if (test->in[0] != number) continue;
            if (cond == Cond::Lt) return true;
        }
        return false;
    }
    static bool seenAtLeastZero(const Ins* number, const Block* block, const Block* until) {
        for (const Block* at = block; at && at != until->idom; at = at->idom) {
            if (at->before.size() != 1) continue;
            const Block* const from = at->before[0];
            if (from->last->op != Op::Branch || from->after[0] == from->after[1]) continue;
            const Ins* const test = from->last->in[0];
            if (test->op != Op::Cmp || test->in[0] != number || test->in[1]->op != Op::Const) continue;
            const Cond cond = from->after[0] == at ? test->cond : opposite(test->cond);
            if ((cond == Cond::Ge && test->in[1]->imm >= 0) || (cond == Cond::Gt && test->in[1]->imm >= -1)) return true;
        }
        return false;
    }

    bool notNegative(const Ins* ins, int depth = 0) const {
        if (ins->kind != K::I32 || depth > 6) return false;
        switch (ins->op) {
            case Op::Const: return ins->imm >= 0;
            case Op::Load: return isLength(ins) || ins->mem == M::U8 || ins->mem == M::U16;
            case Op::Zext8: case Op::Zext16: case Op::Cmp: return true;
            case Op::And: return notNegative(ins->in[0], depth + 1) || notNegative(ins->in[1], depth + 1);
            case Op::Or: case Op::Div: case Op::DivU: case Op::RemU: return notNegative(ins->in[0], depth + 1) && notNegative(ins->in[1], depth + 1);
            case Op::Rem: return notNegative(ins->in[0], depth + 1);
            case Op::Shr: return notNegative(ins->in[0], depth + 1);
            case Op::ShrU: return ins->in[1]->op == Op::Const && (ins->in[1]->imm & 31) != 0;
            case Op::Phi:
                for (const Ins* const input : *ins->list) {
                    if (input == ins) continue;
                    if (input->op == Op::Add && input->in[0] == ins && input->in[1]->op == Op::Const && input->in[1]->imm == 1 && input->block && seenBelow(ins, input->block, ins->block)) continue;
                    if (!notNegative(input, depth + 1)) return false;
                }
                return true;
            default: break;
        }
        for (const Fact& fact : facts) {
            if (fact.a == ins && fact.b->op == Op::Const && ((fact.cond == Cond::Ge && fact.b->imm >= 0) || (fact.cond == Cond::Gt && fact.b->imm >= -1))) return true;
            // Below something that is no negative number, both taken without a sign.
            if (fact.a == ins && fact.cond == Cond::LtU && fact.b != ins && notNegative(fact.b, depth + 1)) return true;
        }
        return false;
    }
    // Less than the length, taken with a sign.
    bool below(const Ins* ins, const Ins* length, int depth = 0) const {
        if (depth > 6) return false;
        if (holds(Cond::Lt, ins, length)) return true;
        for (const Fact& fact : facts) if (fact.a == ins && fact.b == length && fact.cond == Cond::LtU) return true;
        if (ins->op == Op::Add && ins->in[1]->op == Op::Const && ins->in[1]->imm < 0) {
            if (ins->in[0] == length && notNegative(length)) return true;
            if (notNegative(ins->in[0], depth + 1) && below(ins->in[0], length, depth + 1)) return true;
        }
        if (ins->op == Op::Phi) {
            for (const Ins* const input : *ins->list) {
                if (input == ins) continue;
                if (input->op == Op::Add && input->in[0] == ins && input->in[1]->op == Op::Const && input->in[1]->imm < 0 && input->in[1]->imm > -65536 && input->block && seenAtLeastZero(ins, input->block, ins->block)) continue;
                if (!below(input, length, depth + 1)) return false;
            }
            return true;
        }
        if (ins->op == Op::Const && ins->imm >= 0) {
            for (const Fact& fact : facts) {
                if (fact.b == length && fact.a->op == Op::Const && fact.a->imm >= ins->imm && (fact.cond == Cond::Lt || fact.cond == Cond::LtU)) return true;
                if (fact.a == length && fact.b->op == Op::Const && ((fact.cond == Cond::Gt && fact.b->imm >= ins->imm) || (fact.cond == Cond::Ge && fact.b->imm > ins->imm) || (fact.cond == Cond::Eq && fact.b->imm > ins->imm) || (fact.cond == Cond::GtU && u32(fact.b->imm) >= u32(ins->imm)))) return true;
            }
        }
        return false;
    }

    void learn(Cond cond, Ins* a, Ins* b) {
        if (cond >= Cond::FEq) return;
        facts.push_back({cond, a, b});
        if (cond == Cond::Ne && b->op == Op::Const && b->imm == 0) present.push_back(a);
    }

    // ---- What memory holds

    void forget(const void* alias) {
        if (!alias) { memory.clear(); return; }
        memory.erase(std::remove_if(memory.begin(), memory.end(), [&](const Memory& known) { return !known.alias || known.alias == alias; }), memory.end());
    }
    static const Slot* privateSlot(const Ins* address) { return address->op == Op::SlotAddr ? static_cast<const Slot*>(address->ref) : nullptr; }

    void visit(Block* block) {
        const size_t factCount = facts.size(), presentCount = present.size(), readyCount = ready.size(), valueCount = values.size();
        if (block->before.size() != 1) memory.clear();
        const std::vector<Memory> before = memory;
        if (block->before.size() == 1) {
            const Block* const from = block->before[0];
            if (from->last->op == Op::Branch && from->after[0] != from->after[1]) {
                Ins* const test = resolve(from->last->in[0]);
                const bool yes = from->after[0] == block;
                if (test->op == Op::Cmp) learn(yes ? test->cond : opposite(test->cond), test->in[0], test->in[1]);
                else if (yes) present.push_back(test);
            }
        }
        for (Ins *ins = block->first, *next; ins; ins = next) {
            next = ins->after;
            eachInput(ins, [&](Ins*& input) { input = resolve(input); });
            one(ins);
        }
        for (Block* const child : block->children) {
            const std::vector<Memory> kept = memory;
            if (child->before.size() != 1 || child->before[0] != block) memory.clear();
            visit(child);
            memory = kept;
        }
        memory = before;
        facts.resize(factCount);
        present.resize(presentCount);
        ready.resize(readyCount);
        while (values.size() > valueCount) {
            chains[values.back().key & (chains.size() - 1)] = values.back().next;
            values.pop_back();
        }
    }

    // Puts what a simplification made in front of the place it is needed at.
    void settle(Ins* place, Ins* ins) {
        if (ins->block) return;
        for (Ins* const input : ins->in) if (input) settle(place, input);
        c.insertBefore(place, ins);
    }

    bool number(Ins* ins) {
        const u64 key = keyOf(ins);
        i32& chain = chains[key & (chains.size() - 1)];
        for (i32 n = chain; n >= 0; n = values[size_t(n)].next) {
            const Same& same = values[size_t(n)];
            if (same.key != key || !alike(same.ins, ins)) continue;
            // The first one was made before that was sure, so it is known from here on only.
            if (ins->flags & NOT_NULL) present.push_back(same.ins);
            replace(ins, same.ins);
            c.remove(ins);
            return true;
        }
        values.push_back({key, ins, chain});
        chain = i32(values.size()) - 1;
        return false;
    }

    void one(Ins* ins) {
        if (ins->op == Op::Nop && ins->in[0]) { replace(ins, ins->in[0]); c.remove(ins); return; }
        if (ins->op == Op::Phi) {
            // The same from everywhere is no choice.
            Ins* only = nullptr;
            bool single = true;
            for (Ins* const input : *ins->list) {
                if (input == ins) continue;
                if (only && only != input) single = false;
                only = input;
            }
            if (single && only) { replace(ins, only); c.remove(ins); return; }
            bool all = true;
            for (Ins* const input : *ins->list) all &= input == ins || (input->flags & NOT_NULL);
            if (all) ins->flags |= NOT_NULL;
            return;
        }
        if (isPure(ins)) {
            Ins* const other = simplify(c, ins);
            if (other != ins) {
                settle(ins, other);
                replace(ins, resolve(other));
                c.remove(ins);
                return;
            }
            for (Ins* const input : ins->in) if (input && !input->block) settle(ins, input);
            if (ins->op == Op::Cmp) {
                if (ins->cond < Cond::FEq && (ins->cond == Cond::Eq || ins->cond == Cond::Ne) && ins->in[1]->op == Op::Const && ins->in[1]->imm == 0 && ins->in[0]->kind == K::I64 && isPresent(ins->in[0])) return known(ins, ins->cond == Cond::Ne);
                if (ins->cond < Cond::FEq) {
                    if (holds(ins->cond, ins->in[0], ins->in[1])) return known(ins, 1);
                    if (holds(opposite(ins->cond), ins->in[0], ins->in[1])) return known(ins, 0);
                }
            }
            number(ins);
            return;
        }
        switch (ins->op) {
            case Op::NullCheck:
                if (isPresent(ins->in[0])) { c.remove(ins); return; }
                present.push_back(ins->in[0]);
                return;
            case Op::Check: {
                Ins *const a = ins->in[0], *const b = ins->in[1];
                if (a->op == Op::Const && b->op == Op::Const && !compareInt(ins->cond, a->kind, a->imm, b->imm)) { c.remove(ins); return; }
                if (holds(opposite(ins->cond), a, b)) { c.remove(ins); return; }
                if (ins->exit == Exit::Index && a->kind == K::I32 && below(a, b) && notNegative(a)) { c.remove(ins); return; }
                learn(opposite(ins->cond), a, b);
                return;
            }
            case Op::InitClass:
                if (std::find(ready.begin(), ready.end(), ins->ref) != ready.end()) { c.remove(ins); return; }
                ready.push_back(static_cast<Class*>(ins->ref));
                memory.clear();
                return;
            case Op::Load: {
                Ins* const base = ins->in[0];
                if ((ins->flags & MAY_BE_NULL) && isPresent(base)) ins->flags &= u8(~MAY_BE_NULL);
                if (ins->alias == &aliasTable && base->exact) {
                    Ins* const table = c.make(Op::Sym, K::I64);
                    table->sym = SymKind::Table;
                    table->ref = base->exact;
                    table->flags = NOT_NULL;
                    c.insertBefore(ins, table);
                    replace(ins, table);
                    c.remove(ins);
                    number(table);
                    return;
                }
                if (ins->flags & ORDERED) { memory.clear(); present.push_back(base); return; }
                if (fixed(ins)) {
                    const bool traps = ins->flags & MAY_BE_NULL;
                    ins->flags &= u8(~MAY_BE_NULL);
                    if (number(ins)) return;
                    if (traps) { ins->flags |= MAY_BE_NULL; present.push_back(base); }
                    return;
                }
                for (const Memory& known : memory) {
                    if (known.base != base || known.index != ins->in[1] || known.imm != ins->imm || known.shift != ins->shift || known.mem != ins->mem) continue;
                    Ins* value = known.value;
                    if (value->kind != ins->kind) break;
                    replace(ins, value);
                    c.remove(ins);
                    return;
                }
                if (ins->flags & MAY_BE_NULL) present.push_back(base);
                memory.push_back({base, ins->in[1], ins->imm, ins->shift, ins->mem, ins->alias, ins});
                return;
            }
            case Op::Store: case Op::StoreRef: {
                Ins* const base = ins->in[0];
                if ((ins->flags & MAY_BE_NULL) && isPresent(base)) ins->flags &= u8(~MAY_BE_NULL);
                if (ins->flags & MAY_BE_NULL) present.push_back(base);
                if (ins->flags & ORDERED) { memory.clear(); return; }
                forget(ins->alias);
                // Small numbers are cut on their way, so only whole ones are known afterwards.
                if (ins->mem >= M::I32) memory.push_back({base, ins->in[1], ins->imm, ins->shift, ins->mem, ins->alias, ins->in[2]});
                return;
            }
            case Op::Copy:
                if ((ins->flags & MAY_BE_NULL) && isPresent(ins->in[0]) && isPresent(ins->in[1])) ins->flags &= u8(~MAY_BE_NULL);
                forget(ins->alias);
                return;
            case Op::Zero: forget(nullptr); return;
            case Op::New: return;
            case Op::Fence: case Op::Call: case Op::AtomicExchange: case Op::AtomicCompare: case Op::AtomicAdd: case Op::HandlerEntry: memory.clear(); return;
            case Op::Branch: {
                Ins* test = ins->in[0];
                // Comparing what a comparison gave: the comparison itself is asked.
                if (test->op == Op::Const) {
                    Block* const gone = block(ins)->after[test->imm ? 1 : 0];
                    Block* const stays = block(ins)->after[test->imm ? 0 : 1];
                    if (gone == stays) return;
                    cut.push_back({ins->block, gone});
                    return;
                }
                return;
            }
            default: return;
        }
    }
    static Block* block(const Ins* ins) { return ins->block; }
    void known(Ins* ins, i64 value) {
        Ins* const constant = c.constant(ins->kind, value);
        c.insertBefore(ins, constant);
        replace(ins, constant);
        c.remove(ins);
    }

    struct Cut { Block *from, *to; };
    std::vector<Cut> cut;

    void run() {
        visit(c.blocks[0]);
        for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) eachInput(ins, [&](Ins*& input) { input = resolve(input); });
        for (const Cut& way : cut) {
            Ins* const end = way.from->last;
            end->op = Op::Jump;
            end->in[0] = nullptr;
            const size_t index = size_t(std::find(way.to->before.begin(), way.to->before.end(), way.from) - way.to->before.begin());
            way.to->before.erase(way.to->before.begin() + long(index));
            for (Ins* ins = way.to->first; ins && ins->op == Op::Phi; ins = ins->after) ins->list->erase(ins->list->begin() + long(index));
            way.from->after.erase(std::find(way.from->after.begin(), way.from->after.end(), way.to));
        }
    }
};

void unused(Compiler& c) {
    for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) ins->uses = 0;
    for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) eachInput(ins, [&](Ins*& input) { if (input != ins) input->uses++; });
    std::vector<Ins*> work;
    const auto drops = [](const Ins* ins) {
        return !ins->uses && (isPure(ins) || ins->op == Op::Phi || (ins->op == Op::Load && !(ins->flags & (MAY_BE_NULL | ORDERED))) ||
            (ins->op == Op::New && !static_cast<Class*>(ins->ref)->finalizer));
    };
    for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) if (drops(ins)) work.push_back(ins);
    while (!work.empty()) {
        Ins* const ins = work.back();
        work.pop_back();
        if (!ins->block) continue;
        eachInput(ins, [&](Ins*& input) { if (input != ins && !--input->uses && drops(input)) work.push_back(input); });
        c.remove(ins);
    }
    // One whose only task is to find out whether something is there.
    for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) {
        if (ins->op != Op::Load || ins->uses || (ins->flags & ORDERED) || ins->in[1] || ins->imm > 0xFF) continue;
        ins->op = Op::NullCheck;
        ins->kind = K::None;
        ins->alias = nullptr;
        ins->imm = 0;
    }
}

// ---- Loops

bool heavyConstant(const Ins* ins) {
    // Reals that take several instructions to make; everything else is made again where it is needed.
    return ins->op == Op::Const && isFloat(ins->kind) && ins->imm != 0;
}

// The blocks from which the head can be reached again.
std::vector<Block*> bodyOf(Block* head, std::vector<bool>& inside) {
    const auto dominated = [&](const Block* block) {
        while (block && block->order > head->order) block = block->idom;
        return block == head;
    };
    std::vector<Block*> body{head}, work;
    inside[size_t(head->order)] = true;
    for (Block* const from : head->before) if (dominated(from)) work.push_back(from);
    while (!work.empty()) {
        Block* const block = work.back();
        work.pop_back();
        if (inside[size_t(block->order)]) continue;
        inside[size_t(block->order)] = true;
        body.push_back(block);
        work.insert(work.end(), block->before.begin(), block->before.end());
    }
    std::sort(body.begin(), body.end(), [](const Block* a, const Block* b) { return a->order < b->order; });
    return body;
}

// Whether memory is there no matter which way the program goes.
bool solid(const Ins* address) {
    if (address->op == Op::Sym) return true;
    if (address->op == Op::Add) return address->in[1]->op == Op::Const && solid(address->in[0]);
    return address->flags & NOT_NULL;
}

void hoist(Compiler& c) {
    std::vector<Block*> heads;
    for (Block* const block : c.blocks) if (block->loop == block) heads.push_back(block);
    // The inner ones first: what leaves them may leave the outer one as well.
    std::sort(heads.begin(), heads.end(), [](const Block* a, const Block* b) { return a->depth != b->depth ? a->depth > b->depth : a->order < b->order; });
    for (Block* const head : heads) {
        if (head->handler >= 0) continue;
        std::vector<bool> inside(c.blocks.size());
        const std::vector<Block*> body = bodyOf(head, inside);
        Block* entry = nullptr;
        bool single = true;
        for (Block* const from : head->before) {
            if (inside[size_t(from->order)]) continue;
            single = !entry;
            entry = from;
        }
        if (!entry || !single || entry->last->op != Op::Jump || entry->region != head->region) continue;
        bool calls = false;
        std::set<const void*> written;
        bool anything = false;
        for (const Block* const block : body) for (const Ins* ins = block->first; ins; ins = ins->after) {
            if (ins->op == Op::Call || ins->op == Op::InitClass || ins->op == Op::Fence || (ins->flags & ORDERED) || (ins->op >= Op::AtomicExchange && ins->op <= Op::AtomicAdd) || ins->op == Op::CallFinally) calls = true;
            if (ins->op == Op::Store || ins->op == Op::StoreRef || ins->op == Op::Copy || ins->op == Op::Zero) {
                if (ins->alias) written.insert(ins->alias);
                else anything = true;
            }
        }
        const auto outside = [&](const Ins* ins) {
            for (const Ins* const input : ins->in) if (input && inside[size_t(input->block->order)]) return false;
            return true;
        };
        for (bool changed = true; changed;) {
            changed = false;
            for (Block* const block : body) {
                bool always = block == head;  // nothing before it in the loop has been seen from outside
                for (Ins *ins = block->first, *next; ins; ins = next) {
                    next = ins->after;
                    if (ins->op == Op::Phi) continue;
                    bool moves = false;
                    if (ins->op == Op::Const) moves = heavyConstant(ins);
                    else if (ins->op == Op::Sym || ins->op == Op::SlotAddr) moves = false;
                    else if (isPure(ins)) {
                        // Those that cost nothing extra stay where they are: a register for the whole loop is dearer.
                        moves = outside(ins) && ins->op != Op::Cmp && !((ins->op == Op::Add) && ins->in[1]->op == Op::Const) && !(ins->in[0]->op == Op::Const) &&
                            ins->op != Op::Div && ins->op != Op::Rem && ins->op != Op::DivU && ins->op != Op::RemU;
                    } else if (ins->op == Op::Load && !(ins->flags & ORDERED) && outside(ins)) {
                        const bool same = Optimizer::fixed(ins) || (!calls && !anything && ins->alias && !written.count(ins->alias));
                        // What was only made sure of inside of the loop may be missing in front of it.
                        moves = same && (always || (!ins->in[1] && solid(ins->in[0])));
                    }
                    if (moves) {
                        c.remove(ins);
                        c.insertBefore(entry->last, ins);
                        changed = true;
                    } else if (!isPure(ins) && ins->op != Op::Load) {
                        always = false;
                    }
                }
            }
        }
    }
}

// ---- Choosing without a jump

bool chooses(Compiler& c) {
    bool any = false;
    for (Block* const block : c.blocks) {
        if (!block->last || block->last->op != Op::Branch || block->after[0] == block->after[1]) continue;
        const auto light = [&](const Block* side) {
            if (side->before.size() != 1 || side->after.size() != 1 || side->last->op != Op::Jump || side->region != block->region || side->handler >= 0) return false;
            int count = 0;
            for (const Ins* ins = side->first; ins != side->last; ins = ins->after) {
                if (!isPure(ins) || ins->op == Op::Div || ins->op == Op::Rem || ins->op == Op::DivU || ins->op == Op::RemU || ins->op == Op::FDiv || ins->op == Op::FSqrt) return false;
                count += ins->op != Op::Const && ins->op != Op::SlotAddr;
            }
            return count <= 2;
        };
        Block *const yes = block->after[0], *const no = block->after[1];
        Block* join = nullptr;
        if (light(yes) && yes->after[0] == no) join = no;
        else if (light(no) && no->after[0] == yes) join = yes;
        else if (light(yes) && light(no) && yes->after[0] == no->after[0]) join = yes->after[0];
        if (!join || join == block || join->handler >= 0 || yes->cold != no->cold) continue;
        int phis = 0;
        for (const Ins* ins = join->first; ins && ins->op == Op::Phi; ins = ins->after) phis++;
        if (!phis || phis > 3) continue;
        const auto arm = [&](Block* side) { return size_t(std::find(join->before.begin(), join->before.end(), side == join ? block : side) - join->before.begin()); };
        Ins* const test = block->last->in[0];
        // Both sides are done, then one of the results is taken.
        for (Block* const side : {yes, no}) {
            if (side == join) continue;
            while (side->first != side->last) {
                Ins* const ins = side->first;
                c.remove(ins);
                c.insertBefore(block->last, ins);
            }
        }
        const size_t a = arm(yes), b = arm(no);
        for (Ins* ins = join->first; ins && ins->op == Op::Phi; ins = ins->after) {
            Ins *const first = (*ins->list)[a], *const second = (*ins->list)[b];
            Ins* chosen = first;
            if (first != second) {
                chosen = c.make(Op::Select, ins->kind, test, first, second);
                chosen->flags = first->flags & second->flags & NOT_NULL;
                c.insertBefore(block->last, chosen);
            }
            (*ins->list)[std::min(a, b)] = chosen;
            ins->list->erase(ins->list->begin() + long(std::max(a, b)));
        }
        join->before[std::min(a, b)] = block;
        join->before.erase(join->before.begin() + long(std::max(a, b)));
        for (Block* const side : {yes, no}) {
            if (side == join) continue;
            side->before.clear();
            side->after.clear();
        }
        block->last->op = Op::Jump;
        block->last->in[0] = nullptr;
        block->after = {join};
        any = true;
    }
    return any;
}

} // namespace

void Compiler::optimize() {
    const auto tidy = [&] { order(); dominators(); };
    Optimizer(*this).run();
    tidy();
    if (chooses(*this)) tidy();
    // Loops get a block in front of them for what they need only once.
    bool made = false;
    for (size_t n = 0; n < blocks.size(); n++) {
        Block* const head = blocks[n];
        if (head->loop != head || head->handler >= 0) continue;
        std::vector<Block*> outer;
        for (Block* const from : head->before) if (from->order < head->order) outer.push_back(from);
        if (outer.size() == 1 && outer[0]->last->op == Op::Jump) continue;
        if (outer.empty()) continue;
        Block* const entry = newBlock();
        entry->region = head->region;
        entry->reached = true;
        for (Ins* phi = head->first; phi && phi->op == Op::Phi; phi = phi->after) {
            Ins* const joined = make(Op::Phi, phi->kind);
            joined->list = newList();
            append(entry, joined);
            std::vector<Ins*> rest;
            for (size_t k = 0; k < head->before.size(); k++) (head->before[k]->order < head->order ? *joined->list : rest).push_back((*phi->list)[k]);
            rest.push_back(joined);
            *phi->list = rest;
        }
        append(entry, make(Op::Jump, K::None));
        std::vector<Block*> back;
        for (Block* const from : head->before) if (from->order >= head->order) back.push_back(from);
        for (Block* const from : outer) {
            // Two ways from one block may both lead here.
            const auto at = std::find(from->after.begin(), from->after.end(), head);
            *at = entry;
            entry->before.push_back(from);
        }
        back.push_back(entry);
        head->before = back;
        entry->after.push_back(head);
        made = true;
    }
    if (made) tidy();
    hoist(*this);
    Optimizer(*this).run();
    unused(*this);
    order();
    dominators();
}

} // namespace clr
