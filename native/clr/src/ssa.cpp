// Which blocks there are, in what order they are reached, and variables turned into values.
#include <algorithm>

#include "ir.h"

namespace clr {

static void unlink(Block* from, Block* to) {
    const auto at = std::find(to->before.begin(), to->before.end(), from);
    if (at == to->before.end()) return;
    const size_t index = size_t(at - to->before.begin());
    to->before.erase(at);
    for (Ins* ins = to->first; ins && ins->op == Op::Phi; ins = ins->after) ins->list->erase(ins->list->begin() + long(index));
}

void Compiler::order() {
    for (Block* const block : blocks) block->reached = false;
    std::vector<Block*> done;
    std::vector<std::pair<Block*, size_t>> path{{blocks[0], 0}};
    blocks[0]->reached = true;
    while (!path.empty()) {
        auto& [block, next] = path.back();
        if (next == block->after.size()) {
            done.push_back(block);
            path.pop_back();
            continue;
        }
        // The way that stays in a loop is taken last, which puts it right behind.
        const size_t which = block->after.size() == 2 && block->after[1]->depth < block->after[0]->depth ? 1 - next : next;
        next++;
        Block* const to = block->after[which];
        if (to->reached) continue;
        to->reached = true;
        path.push_back({to, 0});
    }
    std::vector<Block*> kept(done.rbegin(), done.rend());
    for (Block* const block : blocks) if (!block->reached) for (Block* const to : block->after) if (to->reached) unlink(block, to);
    // A block that only one other goes on to is a part of that one.
    for (Block*& block : kept) {
        if (!block) continue;
        while (block->after.size() == 1 && block->last->op == Op::Jump) {
            Block* const next = block->after[0];
            if (next == block || next->before.size() != 1 || next->region != block->region || next->handler >= 0 || next == blocks[0]) break;
            for (Ins* ins = next->first; ins && ins->op == Op::Phi; ins = next->first) {
                // One way in: the phi is what comes that way.
                Ins* const value = (*ins->list)[0];
                ins->op = Op::Nop;
                ins->in[0] = value;
                remove(ins);
                insertBefore(block->last, ins);
            }
            remove(block->last);
            while (Ins* const ins = next->first) {
                remove(ins);
                append(block, ins);
            }
            block->after = next->after;
            block->cold |= next->cold;
            for (Block* const to : block->after) std::replace(to->before.begin(), to->before.end(), next, block);
            next->after.clear();
            next->reached = false;
            *std::find(kept.begin(), kept.end(), next) = nullptr;
        }
    }
    kept.erase(std::remove(kept.begin(), kept.end(), nullptr), kept.end());
    for (Block* const block : blocks) if (!block->reached) delete block;
    blocks = kept;
    for (size_t n = 0; n < blocks.size(); n++) blocks[n]->order = i32(n);
    for (Handler* const handler : handlers) {
        const auto gone = [&](Block*& block) { if (block && std::find(blocks.begin(), blocks.end(), block) == blocks.end()) block = nullptr; };
        gone(handler->entry);
        gone(handler->filter);
        gone(handler->leave);
    }
    // A finally that never gets to its end goes on nowhere, and what would have come after it is gone.
    for (Block* const block : blocks) {
        if (block->last && block->last->op == Op::CallFinally && std::find(blocks.begin(), blocks.end(), block->last->alias) == blocks.end()) block->last->alias = nullptr;
    }
    for (Region& region : regions) if (region.enter && std::find(blocks.begin(), blocks.end(), region.enter) == blocks.end()) region.enter = nullptr;
    // What only rare code leads to is rare.
    for (Block* const block : blocks) {
        if (block->cold || block->before.empty() || block == blocks[0]) continue;
        bool all = true;
        for (const Block* const from : block->before) all &= from->cold && from->order < block->order;
        block->cold = all;
    }
}

void Compiler::dominators() {
    for (Block* const block : blocks) {
        block->idom = nullptr;
        block->children.clear();
        block->depth = 0;
        block->loop = nullptr;
    }
    blocks[0]->idom = blocks[0];
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t n = 1; n < blocks.size(); n++) {
            Block* const block = blocks[n];
            Block* best = nullptr;
            for (Block* from : block->before) {
                if (!from->idom) continue;
                if (!best) { best = from; continue; }
                while (from != best) {
                    while (from->order > best->order) from = from->idom;
                    while (best->order > from->order) best = best->idom;
                }
            }
            if (best != block->idom) { block->idom = best; changed = true; }
        }
    }
    blocks[0]->idom = nullptr;
    for (size_t n = 1; n < blocks.size(); n++) if (blocks[n]->idom) blocks[n]->idom->children.push_back(blocks[n]);
    // Loops, the outer ones first, so that the innermost is what stays.
    const auto dominates = [](const Block* a, const Block* b) {
        while (b && b->order > a->order) b = b->idom;
        return a == b;
    };
    for (Block* const head : blocks) {
        std::vector<Block*> work;
        for (Block* const from : head->before) if (dominates(head, from)) work.push_back(from);
        if (work.empty()) continue;
        std::vector<bool> inside(blocks.size());
        inside[size_t(head->order)] = true;
        head->depth++;
        head->loop = head;
        while (!work.empty()) {
            Block* const block = work.back();
            work.pop_back();
            if (inside[size_t(block->order)]) continue;
            inside[size_t(block->order)] = true;
            block->depth++;
            block->loop = head;
            for (Block* const from : block->before) work.push_back(from);
        }
    }
}

// ---- Variables

namespace {

struct Promoter {
    Compiler& c;
    i32 count = 0;
    std::vector<Leaf> leaf;                 // of each variable
    std::vector<Slot*> owner;
    Bits liveIn;

    static Slot* slotOf(const Ins* ins) { return ins && ins->op == Op::SlotAddr ? static_cast<Slot*>(ins->ref) : nullptr; }
    static bool open(const Slot* slot) { return slot && !slot->exposed; }

    static int leafAt(const Slot* slot, i64 offset) {
        for (size_t n = 0; n < slot->leaves.size(); n++) if (slot->leaves[n].offset == offset) return int(n);
        return -1;
    }

    // Whether an access is of one part, or of whole parts together.
    static bool fits(const Slot* slot, i64 offset, M mem) {
        const u32 size = memorySize(mem);
        const int exact = leafAt(slot, offset);
        if (exact >= 0 && memorySize(slot->leaves[size_t(exact)].mem) == size) return true;
        if (mem != M::I64) return false;
        bool any = false;
        for (const Leaf& leaf : slot->leaves) {
            const i64 from = leaf.offset, to = from + memorySize(leaf.mem);
            if (to <= offset || from >= offset + 8) continue;
            if (from < offset || to > offset + 8) return false;
            any = true;
        }
        return any;
    }

    static void classLeaves(Class* cls, std::vector<Leaf>& out) { leavesOf(cls, 0, out); }

    void look() {
        for (Slot* const slot : c.slots) {
            if (slot->exposed) continue;
            if (!slot->type) slot->leaves = {{0, M::I64, false}};
            else if (isPlain(slot->type)) slot->leaves = {{0, memoryOf(slot->type), isReference(slot->type)}};
            else classLeaves(slot->type->cls, slot->leaves);
            // Copied part by part, the bytes that no field tells of would be lost.
            if (slot->type && !isPlain(slot->type) && slot->type->cls->untold) slot->exposed = true;
            std::sort(slot->leaves.begin(), slot->leaves.end(), [](const Leaf& a, const Leaf& b) { return a.offset < b.offset; });
            if (slot->leaves.size() > 16) slot->exposed = true;
            for (size_t n = 1; n < slot->leaves.size(); n++) if (slot->leaves[n].offset < slot->leaves[n - 1].offset + memorySize(slot->leaves[n - 1].mem)) slot->exposed = true;
        }
        for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) {
            eachInput(ins, [&](Ins*& input) {
                Slot* const slot = slotOf(input);
                if (!slot || slot->exposed) return;
                const i64 at = input->imm;
                bool good = false;
                if ((ins->op == Op::Load || ins->op == Op::Store) && &input == &ins->in[0] && !ins->in[1]) good = fits(slot, at + ins->imm, ins->mem);
                else if (ins->op == Op::Zero) good = true;
                else if (ins->op == Op::Copy) {
                    std::vector<Leaf> leaves;
                    classLeaves(static_cast<Class*>(ins->ref), leaves);
                    good = leaves.size() <= 16 && !static_cast<Class*>(ins->ref)->untold;
                    for (const Leaf& leaf : leaves) {
                        const int own = leafAt(slot, at + leaf.offset);
                        good &= own >= 0 && memorySize(slot->leaves[size_t(own)].mem) == memorySize(leaf.mem);
                    }
                }
                if (!good) slot->exposed = true;
            });
        }
    }

    // Copies and clearing of structs become accesses of their parts.
    void expand() {
        for (Block* const block : c.blocks) for (Ins *ins = block->first, *next; ins; ins = next) {
            next = ins->after;
            if (ins->op == Op::Zero && open(slotOf(ins->in[0]))) {
                Slot* const slot = slotOf(ins->in[0]);
                const i64 from = ins->in[0]->imm;
                for (const Leaf& leaf : slot->leaves) {
                    if (leaf.offset < from || leaf.offset >= from + ins->imm) continue;
                    Ins* const zero = c.constant(kindOf(leaf.mem), 0);
                    c.insertBefore(ins, zero);
                    Ins* const store = c.make(Op::Store, K::None, ins->in[0], nullptr, zero);
                    store->mem = leaf.mem;
                    store->imm = leaf.offset - from;
                    c.insertBefore(ins, store);
                }
                c.remove(ins);
                continue;
            }
            if (ins->op != Op::Copy || !(open(slotOf(ins->in[0])) || open(slotOf(ins->in[1])))) continue;
            Ins *const to = ins->in[0], *const from = ins->in[1];
            const bool heap = !slotOf(to);
            std::vector<Leaf> leaves;
            classLeaves(static_cast<Class*>(ins->ref), leaves);
            std::vector<Ins*> values;
            for (const Leaf& leaf : leaves) {
                Ins* const load = c.make(Op::Load, kindOf(leaf.mem), from);
                load->mem = leaf.mem;
                load->imm = leaf.offset;
                load->alias = ins->alias;
                load->il = ins->il;
                if (!slotOf(from) && !(from->flags & NOT_NULL)) load->flags = MAY_BE_NULL;
                c.insertBefore(ins, load);
                values.push_back(load);
            }
            for (size_t n = 0; n < leaves.size(); n++) {
                const bool reference = heap && leaves[n].reference;
                Ins* const store = c.make(reference ? Op::StoreRef : Op::Store, K::None, to, nullptr, values[n]);
                store->mem = leaves[n].mem;
                store->imm = leaves[n].offset;
                store->alias = ins->alias;
                store->il = ins->il;
                if (heap && !(to->flags & NOT_NULL)) store->flags = MAY_BE_NULL;
                c.insertBefore(ins, store);
            }
            c.remove(ins);
        }
    }

    void number() {
        count = 0;
        leaf.clear();
        owner.clear();
        for (Slot* const slot : c.slots) {
            slot->first = -1;
            if (slot->exposed) continue;
            slot->first = count;
            for (const Leaf& part : slot->leaves) { leaf.push_back(part); owner.push_back(slot); }
            count += i32(slot->leaves.size());
        }
    }

    template <class F> void parts(const Ins* ins, F each) const {
        const Slot* const slot = slotOf(ins->in[0]);
        const i64 at = ins->in[0]->imm + ins->imm;
        const int exact = leafAt(slot, at);
        if (exact >= 0 && memorySize(slot->leaves[size_t(exact)].mem) == memorySize(ins->mem)) return each(slot->first + exact, 0u);
        for (size_t n = 0; n < slot->leaves.size(); n++) {
            const Leaf& leaf = slot->leaves[n];
            if (leaf.offset >= at && leaf.offset < at + 8) each(slot->first + i32(n), u32(leaf.offset - at));
        }
    }
    static bool touches(const Ins* ins, Op op) { return ins->op == op && open(slotOf(ins->in[0])); }

    void liveness() {
        Bits uses(c.blocks.size(), size_t(count)), kills = uses, outs(1, size_t(count));
        liveIn = uses;
        const size_t words = uses.words;
        u64* const out = outs[0];
        for (size_t b = 0; b < c.blocks.size(); b++) for (Ins* ins = c.blocks[b]->first; ins; ins = ins->after) {
            if (touches(ins, Op::Load)) parts(ins, [&](i32 n, u32) { if (!Bits::has(kills[b], size_t(n))) Bits::set(uses[b], size_t(n)); });
            if (touches(ins, Op::Store)) parts(ins, [&](i32 n, u32) { Bits::set(kills[b], size_t(n)); });
        }
        for (bool changed = true; changed;) {
            changed = false;
            for (size_t b = c.blocks.size(); b-- > 0;) {
                std::fill(out, out + words, 0);
                for (const Block* const to : c.blocks[b]->after) for (size_t w = 0; w < words; w++) out[w] |= liveIn[size_t(to->order)][w];
                for (size_t w = 0; w < words; w++) {
                    const u64 in = uses[b][w] | (out[w] & ~kills[b][w]);
                    if (in != liveIn[b][w]) { liveIn[b][w] = in; changed = true; }
                }
            }
        }
    }

    // What a handler reads has to be in memory when it changes in the stretch the handler guards:
    // nobody knows how far that got.
    bool pin() {
        bool any = false;
        for (size_t number = 0; number < c.regions.size(); number++) for (const int index : c.regions[number].clauses) {
            const Handler* const handler = c.handlers[size_t(index)];
            std::vector<bool> guarded(c.blocks.size());
            for (const Block* const block : c.blocks) for (i32 at = block->region; at >= 0; at = c.regions[size_t(at)].parent) if (at == i32(number)) guarded[size_t(block->order)] = true;
            if (handler->filter) {
                std::vector<const Block*> work{handler->filter};
                while (!work.empty()) {
                    const Block* const block = work.back();
                    work.pop_back();
                    if (guarded[size_t(block->order)]) continue;
                    guarded[size_t(block->order)] = true;
                    if (block->last->op != Op::EndFilter) work.insert(work.end(), block->after.begin(), block->after.end());
                }
            }
            for (const Block* const entry : {handler->entry, handler->filter}) {
                if (!entry) continue;
                const u64* const live = liveIn[size_t(entry->order)];
                for (Block* const block : c.blocks) {
                    if (!guarded[size_t(block->order)]) continue;
                    for (Ins* ins = block->first; ins; ins = ins->after)
                        if (touches(ins, Op::Store)) parts(ins, [&](i32 n, u32) { if (Bits::has(live, size_t(n))) { owner[size_t(n)]->exposed = true; any = true; } });
                }
            }
        }
        return any;
    }

    // ---- One value for each place that writes

    std::vector<Ins*> replaced;
    std::vector<Ins*> current;
    Ins* zeroes[5] = {};

    Ins* resolve(Ins* ins) {
        while (ins && ins->id < replaced.size() && replaced[ins->id]) ins = replaced[ins->id];
        return ins;
    }
    void replace(Ins* ins, Ins* by) {
        if (replaced.size() <= ins->id) replaced.resize(c.next + 64);
        if (ins != by) replaced[ins->id] = by;
    }
    Ins* put(Ins* place, Op op, K kind, Ins* a, Ins* b = nullptr) {
        Ins* const made = simplify(c, c.make(op, kind, a, b));
        const auto settle = [&](auto& self, Ins* ins) -> void {
            if (ins->block) return;
            for (Ins* const input : ins->in) if (input) self(self, input);
            c.insertBefore(place, ins);
        };
        settle(settle, made);
        return made;
    }
    Ins* zero(K kind) {
        Ins*& ins = zeroes[int(kind)];
        if (!ins) {
            ins = c.constant(kind, 0);
            Ins* const first = c.blocks[0]->first;
            first ? c.insertBefore(first, ins) : c.append(c.blocks[0], ins);
        }
        return ins;
    }
    static Op widening(M mem) { return mem == M::I8 ? Op::Sext8 : mem == M::U8 ? Op::Zext8 : mem == M::I16 ? Op::Sext16 : Op::Zext16; }

    Ins* read(Ins* load) {
        Ins* sum = nullptr;
        bool whole = false;
        parts(load, [&](i32 n, u32 at) {
            const M own = leaf[size_t(n)].mem;
            Ins* value = current[size_t(n)] ? current[size_t(n)] : zero(kindOf(own));
            if (memorySize(own) == memorySize(load->mem)) {
                whole = true;
                if (load->mem < M::I32) value = put(load, widening(load->mem), K::I32, value);
                else if (value->kind != kindOf(load->mem)) value = put(load, Op::Bits, kindOf(load->mem), value);
                sum = value;
                return;
            }
            if (value->kind == K::F32) value = put(load, Op::Bits, K::I32, value);
            if (own < M::I32) value = put(load, memorySize(own) == 1 ? Op::Zext8 : Op::Zext16, K::I32, value);
            if (value->kind == K::I32) value = put(load, Op::Zext32, K::I64, value);
            if (at) {
                Ins* const by = c.constant(K::I64, at * 8);
                c.insertBefore(load, by);
                value = put(load, Op::Shl, K::I64, value, by);
            }
            sum = sum ? put(load, Op::Or, K::I64, sum, value) : value;
        });
        (void)whole;
        return sum;
    }

    void write(Ins* store) {
        Ins* const value = store->in[2];
        parts(store, [&](i32 n, u32 at) {
            const M own = leaf[size_t(n)].mem;
            Ins* part = value;
            if (memorySize(own) != memorySize(store->mem)) {
                if (at) {
                    Ins* const by = c.constant(K::I64, at * 8);
                    c.insertBefore(store, by);
                    part = put(store, Op::ShrU, K::I64, part, by);
                }
                part = put(store, Op::Trunc, K::I32, part);
            }
            if (part->kind != kindOf(own)) part = put(store, Op::Bits, kindOf(own), part);
            current[size_t(n)] = part;
        });
    }

    void rename(Block* block) {
        const std::vector<Ins*> kept = current;
        for (Ins *ins = block->first, *next; ins; ins = next) {
            next = ins->after;
            if (ins->op == Op::Phi) {
                if (ins->ref) current[size_t(ins->imm)] = ins;
                continue;
            }
            eachInput(ins, [&](Ins*& input) { input = resolve(input); });
            if (touches(ins, Op::Load)) {
                replace(ins, read(ins));
                c.remove(ins);
            } else if (touches(ins, Op::Store)) {
                write(ins);
                c.remove(ins);
            }
        }
        for (Block* const to : block->after) {
            const size_t index = size_t(std::find(to->before.begin(), to->before.end(), block) - to->before.begin());
            for (Ins* ins = to->first; ins && ins->op == Op::Phi; ins = ins->after) {
                if (!ins->ref) continue;
                Ins* const value = current[size_t(ins->imm)];
                (*ins->list)[index] = value ? value : zero(ins->kind);
            }
        }
        for (Block* const child : block->children) rename(child);
        current = kept;
    }

    void run() {
        look();
        expand();
        number();
        liveness();
        if (!c.regions.empty() && pin()) {
            number();
            liveness();
        }
        // Where ways that wrote different things come together.
        std::vector<std::vector<Block*>> frontier(c.blocks.size());
        for (Block* const block : c.blocks) {
            if (block->before.size() < 2) continue;
            for (Block* from : block->before) for (; from && from != block->idom; from = from->idom) {
                auto& all = frontier[size_t(from->order)];
                if (std::find(all.begin(), all.end(), block) == all.end()) all.push_back(block);
            }
        }
        std::vector<std::vector<Block*>> writers(static_cast<size_t>(count));
        for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after)
            if (touches(ins, Op::Store)) parts(ins, [&](i32 n, u32) { if (writers[size_t(n)].empty() || writers[size_t(n)].back() != block) writers[size_t(n)].push_back(block); });
        for (i32 n = 0; n < count; n++) {
            std::vector<Block*> work = writers[size_t(n)];
            std::vector<bool> placed(c.blocks.size());
            while (!work.empty()) {
                Block* const block = work.back();
                work.pop_back();
                for (Block* const to : frontier[size_t(block->order)]) {
                    if (placed[size_t(to->order)] || !Bits::has(liveIn[size_t(to->order)], size_t(n))) continue;
                    placed[size_t(to->order)] = true;
                    if (to->handler >= 0) c.failure = "a handler is reached with different values";
                    Ins* const phi = c.make(Op::Phi, kindOf(leaf[size_t(n)].mem));
                    phi->list = c.newList();
                    phi->list->resize(to->before.size());
                    phi->ref = this;
                    phi->imm = n;
                    to->first ? c.insertBefore(to->first, phi) : c.append(to, phi);
                    work.push_back(to);
                }
            }
        }
        current.assign(size_t(count), nullptr);
        replaced.assign(c.next + 64, nullptr);
        rename(c.blocks[0]);
        for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) {
            if (ins->op == Op::Phi && ins->ref) { ins->ref = nullptr; ins->imm = 0; }
            eachInput(ins, [&](Ins*& input) { input = resolve(input); });
        }
    }
};

} // namespace

void Compiler::promote() { Promoter{*this}.run(); }

} // namespace clr
