// Linear scan over parts of lifetimes (after Wimmer and Moessenboeck, "Optimized Interval
// Splitting in a Linear Scan Register Allocator"): a value may move between registers and
// memory, and it only does so where it has to.
#include "allocate.h"

#include <algorithm>
#include <queue>

namespace clr {

namespace {

constexpr i32 NEVER = INT32_MAX;

struct Allocator {
    Compiler& c;
    std::vector<Interval*> all;
    std::vector<Ins*> values;
    std::vector<std::vector<u64>> liveIn;
    std::vector<i32> calls, walls;       // where the caller-saved registers are lost, and where all are
    struct Later { bool operator()(const Interval* a, const Interval* b) const { return a->start() != b->start() ? a->start() > b->start() : a->ins->id > b->ins->id; } };
    std::priority_queue<Interval*, std::vector<Interval*>, Later> waiting;
    std::vector<Interval*> active, inactive;

    explicit Allocator(Compiler& compiler) : c(compiler) {}
    ~Allocator() { for (Interval* const one : all) delete one; }

    static bool has(const std::vector<u64>& bits, u32 n) { return bits[n / 64] >> (n % 64) & 1; }

    static bool holdsValue(const Ins* ins) { return ins->kind != K::None && !(ins->flags & CONTAINED); }
    // Where a value may also be used from memory.
    static bool anywhere(const Ins* ins) { return ins->op == Op::Call || ins->op == Op::Return || ins->op == Op::Jump; }

    void number() {
        i32 at = 0;
        for (Block* const block : c.blocks) {
            block->from = at;
            // All that comes in does so at once, before anything else, and so does what a call gives.
            if (block == c.blocks[0]) at += 4;
            for (Ins* ins = block->first; ins; ins = ins->after) {
                if (ins->op == Op::Phi || ins->op == Op::Param) { ins->position = block->from; continue; }
                if (ins->flags & CONTAINED) continue;
                if (ins->op == Op::Result) { ins->position = ins->in[0]->position; continue; }
                ins->position = at;
                if (ins->op == Op::Call) calls.push_back(at + 1);
                if (ins->op == Op::CallFinally) walls.push_back(at + 1);
                at += 4;
            }
            if (at == block->from) at += 4;
            block->to = at;
            if (block->handler >= 0) walls.push_back(block->from);
        }
        std::sort(walls.begin(), walls.end());
    }

    void liveness() {
        for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) {
            ins->interval = nullptr;
            if (!holdsValue(ins)) continue;
            auto* const interval = new Interval();
            interval->ins = ins;
            interval->head = interval;
            ins->interval = interval;
            ins->uses = u32(values.size());
            values.push_back(ins);
            all.push_back(interval);
        }
        const size_t words = (values.size() + 63) / 64;
        std::vector<std::vector<u64>> uses(c.blocks.size(), std::vector<u64>(words)), kills = uses, out = uses;
        liveIn = uses;
        const auto set = [](std::vector<u64>& bits, u32 n) { bits[n / 64] |= 1ull << (n % 64); };
        for (size_t b = 0; b < c.blocks.size(); b++) {
            for (Ins* ins = c.blocks[b]->first; ins; ins = ins->after) {
                if (ins->op != Op::Phi && ins->op != Op::Result && !(ins->flags & CONTAINED)) eachRead(ins, [&](Ins* input) { if (!has(kills[b], input->uses)) set(uses[b], input->uses); });
                if (ins->interval) set(kills[b], ins->uses);
            }
            // What a phi takes is used at the end of the block it comes from.
            for (Block* const to : c.blocks[b]->after) {
                const size_t index = size_t(std::find(to->before.begin(), to->before.end(), c.blocks[b]) - to->before.begin());
                for (Ins* phi = to->first; phi && phi->op == Op::Phi; phi = phi->after) {
                    Ins* const value = (*phi->list)[index];
                    if (value->interval) set(out[b], value->uses);
                }
            }
        }
        const std::vector<std::vector<u64>> given = out;
        for (bool changed = true; changed;) {
            changed = false;
            for (size_t b = c.blocks.size(); b-- > 0;) {
                for (const Block* const to : c.blocks[b]->after) for (size_t w = 0; w < words; w++) out[b][w] |= liveIn[size_t(to->order)][w];
                for (size_t w = 0; w < words; w++) {
                    const u64 in = uses[b][w] | (out[b][w] & ~kills[b][w]);
                    if (in != liveIn[b][w]) { liveIn[b][w] = in; changed = true; }
                }
            }
        }
        for (size_t b = c.blocks.size(); b-- > 0;) {
            Block* const block = c.blocks[b];
            const auto extend = [&](Ins* value, i32 from, i32 to) {
                auto& ranges = value->interval->ranges;
                // Built from the end, so the first one is at the back until all is done.
                if (!ranges.empty() && ranges.back().from <= to) {
                    ranges.back().from = std::min(ranges.back().from, from);
                    ranges.back().to = std::max(ranges.back().to, to);
                } else {
                    ranges.push_back({from, to});
                }
            };
            for (size_t w = 0; w < words; w++) for (u64 bits = out[b][w]; bits; bits &= bits - 1) extend(values[w * 64 + size_t(__builtin_ctzll(bits))], block->from, block->to);
            for (Ins* ins = block->last; ins; ins = ins->before) {
                if (ins->flags & CONTAINED) continue;
                if (ins->interval) {
                    Interval* const own = ins->interval;
                    const i32 at = ins->op == Op::Phi ? block->from : ins->position + 2;
                    if (own->ranges.empty() || own->ranges.back().from > at || own->ranges.back().to <= at) own->ranges.push_back({at, at + 1});
                    else own->ranges.back().from = at;
                    const bool loose = ins->op == Op::Phi || ins->op == Op::Param || ins->op == Op::Call || ins->op == Op::Result || ins->op == Op::HandlerEntry;
                    own->uses.push_back({at, !loose});
                }
                if (ins->op == Op::Phi || ins->op == Op::Result) continue;
                const bool late = ins->op >= Op::AtomicExchange && ins->op <= Op::AtomicAdd;
                const bool loose = anywhere(ins);
                eachRead(ins, [&](Ins* input) {
                    extend(input, block->from, ins->position + (late ? 4 : 1));
                    if (late) input->interval->uses.push_back({ins->position + 3, true});
                    input->interval->uses.push_back({ins->position, !loose});
                });
            }
        }
        for (Ins* const value : values) {
            Interval* const own = value->interval;
            std::reverse(own->ranges.begin(), own->ranges.end());
            std::sort(own->uses.begin(), own->uses.end(), [](const Use& a, const Use& b) { return a.at < b.at; });
        }
        hints();
    }

    static i8 registerOf(const Place& place) { return place.where == Place::Stack ? i8(-1) : i8(place.number + (place.where == Place::Floating ? REAL : 0)); }
    void hints() {
        const auto usable = [](i8 reg) { return reg >= 0 && ((CALLER_SAVED | CALLEE_SAVED) >> reg & 1); };
        for (Block* const block : c.blocks) for (Ins* ins = block->first; ins; ins = ins->after) {
            if (ins->op == Op::Param && ins->interval) { const i8 reg = registerOf(*static_cast<Place*>(ins->ref)); if (usable(reg)) ins->interval->hint = reg; }
            if (ins->op == Op::HandlerEntry && ins->interval) ins->interval->hint = 0;
            if ((ins->op != Op::Call && ins->op != Op::Return) || !ins->call) continue;
            for (size_t n = 0; ins->list && n < ins->list->size(); n++) {
                Ins* const value = (*ins->list)[n];
                const i8 reg = registerOf(ins->call->places[n]);
                if (value->interval && usable(reg) && value->interval->hint < 0 && value->interval->end() <= ins->position + 1) value->interval->hint = reg;
            }
            for (size_t n = 0; n < ins->call->results.size(); n++) if (ins->call->results[n]->interval) ins->call->results[n]->interval->hint = registerOf(ins->call->resultPlaces[n]);
        }
    }

    // ---- Where lifetimes meet

    static i32 meet(const Interval* a, const Interval* b) {
        size_t n = 0, k = 0;
        while (n < a->ranges.size() && k < b->ranges.size()) {
            const Range &x = a->ranges[n], &y = b->ranges[k];
            const i32 from = std::max(x.from, y.from);
            if (from < std::min(x.to, y.to)) return from;
            x.to < y.to ? n++ : k++;
        }
        return NEVER;
    }
    i32 lost(u8 reg, const Interval* interval) const {
        const auto first = [&](const std::vector<i32>& places) {
            for (const Range& range : interval->ranges) {
                const auto at = std::lower_bound(places.begin(), places.end(), range.from);
                if (at != places.end() && *at < range.to) return *at;
            }
            return NEVER;
        };
        const i32 wall = first(walls);
        return CALLER_SAVED >> reg & 1 ? std::min(wall, first(calls)) : wall;
    }
    static i32 nextUse(const Interval* interval, i32 from, bool must) {
        for (const Use& use : interval->uses) if (use.at >= from && (use.must || !must)) return use.at;
        return NEVER;
    }

    // ---- Cutting

    Interval* split(Interval* interval, i32 at) {
        auto* const rest = new Interval();
        all.push_back(rest);
        rest->ins = interval->ins;
        rest->head = interval->head;
        rest->hint = interval->reg >= 0 ? interval->reg : interval->hint;
        rest->next = interval->next;
        interval->next = rest;
        std::vector<Range> kept;
        for (const Range& range : interval->ranges) {
            if (range.to <= at) kept.push_back(range);
            else if (range.from >= at) rest->ranges.push_back(range);
            else { kept.push_back({range.from, at}); rest->ranges.push_back({at, range.to}); }
        }
        interval->ranges = kept;
        std::vector<Use> before;
        for (const Use& use : interval->uses) (use.at < at ? before : rest->uses).push_back(use);
        interval->uses = before;
        return rest;
    }
    const Block* blockAt(i32 at) const {
        const auto found = std::upper_bound(c.blocks.begin(), c.blocks.end(), at, [](i32 value, const Block* block) { return value < block->from; });
        return *(found - 1);
    }
    // The best place to cut between two others: where the least is done again and again.
    i32 cheapest(i32 low, i32 high) const {
        high &= ~3;
        if (high <= low) return high;
        const Block* const last = blockAt(high);
        if (last->from <= low) return high;
        i32 best = high;
        int depth = last->depth;
        for (size_t n = size_t(last->order); n > 0 && c.blocks[n]->from > low; n--) {
            const Block* const block = c.blocks[n];
            const int here = std::min(block->depth, c.blocks[n - 1]->depth);
            if (here < depth) { depth = here; best = block->from; }
        }
        return best;
    }

    void toMemory(Interval* interval) {
        interval->reg = -1;
        if (!madeAgain(interval->ins) && !interval->head->slot) interval->head->slot = c.newSlot(8, 8);
    }
    // From a place on the value is in memory, until a register is needed for it again.
    void spillFrom(Interval* interval, i32 at) {
        Interval* const rest = at <= interval->start() ? interval : split(interval, at);
        if (rest->ranges.empty()) return;
        toMemory(rest);
        const i32 use = nextUse(rest, std::max(at, rest->start()), true);
        if (use == NEVER) return;
        const i32 back = cheapest(std::max(at, rest->start()), use);
        if (back <= rest->start()) {
            // It is needed right away: another register has to do.
            waiting.push(rest);
            return;
        }
        waiting.push(split(rest, back));
    }

    bool isReal(const Interval* interval) const { return isFloat(interval->ins->kind); }

    bool takeFree(Interval* current) {
        const bool real = isReal(current);
        const int first = real ? REAL : 0;
        i32 until[64];
        std::fill(until, until + 64, 0);
        for (int reg = first; reg < first + 32; reg++) if ((CALLER_SAVED | CALLEE_SAVED) >> reg & 1) until[reg] = lost(u8(reg), current);
        for (const Interval* const other : active) if (other->reg >= 0) until[int(other->reg)] = 0;
        for (const Interval* const other : inactive) if (other->reg >= 0) until[int(other->reg)] = std::min(until[int(other->reg)], meet(other, current));
        const i32 start = current->start(), end = current->end();
        const bool cheap = madeAgain(current->ins);
        int best = -1;
        // One that is free all the time: the wished one, then one that costs nothing to use.
        const i8 wish = wished(current);
        if (wish >= first && wish < first + 32 && until[int(wish)] >= end) best = wish;
        for (const u64 set : {CALLER_SAVED, CALLEE_SAVED & c.used, CALLEE_SAVED}) {
            if (best >= 0 || (cheap && set == CALLEE_SAVED)) break;
            for (int reg = first; reg < first + 32 && best < 0; reg++) if ((set >> reg & 1) && until[reg] >= end) best = reg;
        }
        if (best < 0) {
            for (int reg = first; reg < first + 32; reg++) {
                if (cheap && (CALLEE_SAVED & ~c.used) >> reg & 1) continue;
                if (until[reg] > start && (best < 0 || until[reg] > until[best])) best = reg;
            }
            if (best < 0) return false;
            if (wish >= first && wish < first + 32 && until[int(wish)] == until[best]) best = wish;
            // What is left behind the cut has to be worth it.
            const i32 use = nextUse(current, start + 1, false);
            const i32 cut = cheapest(std::max(start, std::min(use, until[best])), until[best]);
            if (cut <= start || cut <= (start & ~3)) return false;
            current->reg = i8(best);
            waiting.push(split(current, cut));
        }
        current->reg = i8(best);
        c.used |= 1ull << best;
        return true;
    }
    i8 wished(const Interval* current) const {
        if (current->hint >= 0) return current->hint;
        const Ins* const ins = current->ins;
        if (ins->op == Op::Phi) {
            for (const Ins* const input : *ins->list) if (input->interval && input->interval->reg >= 0) return input->interval->reg;
        } else {
            // A value that goes into a phi wants to be where that is.
            for (const Block* const to : ins->block->after) for (const Ins* phi = to->first; phi && phi->op == Op::Phi; phi = phi->after)
                if (phi->interval && phi->interval->reg >= 0 && std::find(phi->list->begin(), phi->list->end(), ins) != phi->list->end()) return phi->interval->reg;
        }
        return -1;
    }

    bool takeUsed(Interval* current) {
        const bool real = isReal(current);
        const int first = real ? REAL : 0;
        const i32 start = current->start();
        i32 use[64], blocked[64];
        std::fill(use, use + 64, -1);
        std::fill(blocked, blocked + 64, -1);
        for (int reg = first; reg < first + 32; reg++) if ((CALLER_SAVED | CALLEE_SAVED) >> reg & 1) use[reg] = blocked[reg] = lost(u8(reg), current);
        for (const auto* const list : {&active, &inactive}) for (const Interval* const other : *list) {
            if (other->reg < 0 || isReal(other) != real || (list == &inactive && meet(other, current) == NEVER)) continue;
            // One that began here has to be where it is.
            const i32 next = other->start() >= (start & ~3) + 2 && other->start() <= start ? start : nextUse(other, start & ~3, true);
            use[int(other->reg)] = std::min(use[int(other->reg)], next);
        }
        int best = first;
        for (int reg = first; reg < first + 32; reg++) if (use[reg] > use[best]) best = reg;
        const i32 need = nextUse(current, start, true);
        if (need == NEVER || use[best] < need || (use[best] <= start && need > start)) {
            if (need == start) return false;
            spillFrom(current, start);
            return true;
        }
        if (use[best] <= start) return false;
        if (blocked[best] < current->end()) {
            const i32 cut = cheapest(std::max(start, need), blocked[best]);
            if (cut <= start) return false;
            waiting.push(split(current, cut));
        }
        current->reg = i8(best);
        c.used |= 1ull << best;
        for (auto* const list : {&active, &inactive}) for (size_t n = 0; n < list->size();) {
            Interval* const other = (*list)[n];
            if (other->reg != best || (list == &inactive && meet(other, current) == NEVER)) { n++; continue; }
            list->erase(list->begin() + long(n));
            spillFrom(other, start);
            if (other->reg >= 0 && other->end() > start) { active.push_back(other); }
        }
        return true;
    }

    bool scan() {
        for (Interval* const one : all) if (!one->ranges.empty()) waiting.push(one);
        while (!waiting.empty()) {
            Interval* const current = waiting.top();
            waiting.pop();
            const i32 at = current->start();
            std::vector<Interval*> on, off;
            for (const auto* const list : {&active, &inactive}) for (Interval* const one : *list) {
                if (one->end() <= at) continue;
                (one->covers(at) ? on : off).push_back(one);
            }
            active.swap(on);
            inactive.swap(off);
            current->reg = -1;
            if (!takeFree(current) && !takeUsed(current)) return false;
            if (current->reg >= 0) active.push_back(current);
        }
        return true;
    }

    // ---- Moves between the parts

    void moves() {
        for (Ins* const value : values) {
            Spot last;
            const Interval* before = nullptr;
            for (const Interval* part = value->interval; part; part = part->next) {
                if (part->ranges.empty()) continue;
                if (before && before->end() == part->start() && part->reg >= 0) {
                    const Block* const block = blockAt(part->start());
                    if (block->from != part->start()) c.between.push_back({part->start(), {spotAt(value, before->end() - 1), spotAt(value, part->start()), memoryFor(value->kind)}});
                }
                before = part;
            }
        }
        std::stable_sort(c.between.begin(), c.between.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (Block* const block : c.blocks) for (Block* const to : block->after) {
            std::vector<Move>& where = to->before.size() == 1 ? to->arriving : block->leaving;
            const size_t index = size_t(std::find(to->before.begin(), to->before.end(), block) - to->before.begin());
            const auto add = [&](const Ins* value, const Spot& goal, bool always) {
                const Spot from = spotAt(value, block->to - 1);
                if (from == goal || (goal.where != Spot::Register && !always)) return;
                where.push_back({from, goal, memoryFor(value->kind)});
            };
            const std::vector<u64>& live = liveIn[size_t(to->order)];
            for (size_t w = 0; w < live.size(); w++) for (u64 bits = live[w]; bits; bits &= bits - 1) {
                Ins* const value = values[w * 64 + size_t(__builtin_ctzll(bits))];
                add(value, spotAt(value, to->from), false);
            }
            for (Ins* phi = to->first; phi && phi->op == Op::Phi; phi = phi->after) add((*phi->list)[index], spotAt(phi, to->from), true);
        }
    }
    static M memoryFor(K kind) { return kind == K::I32 ? M::I32 : kind == K::I64 ? M::I64 : kind == K::F32 ? M::F32 : M::F64; }

    void run() {
        number();
        liveness();
        if (!scan()) { c.failure = "there are not enough registers"; return; }
        moves();
    }
};

} // namespace

Spot spotAt(const Ins* ins, i32 position) {
    if (!ins->interval) return {Spot::Again, 0, 0, ins};
    const Interval* found = nullptr;
    for (const Interval* part = ins->interval; part; part = part->next) if (!part->ranges.empty() && part->covers(position)) found = part;
    if (!found) fatal("v%u is asked for at %d, where it is not known", ins->id, position);
    if (found->reg >= 0) return {Spot::Register, u8(found->reg), 0, nullptr};
    if (madeAgain(ins)) return {Spot::Again, 0, 0, ins};
    // The number of the slot stands for its place, which is not known yet.
    return {Spot::Frame, 0, 0, ins};
}

// The order the code gets: what is rare goes to the end, and loops ask at their bottom whether to
// go on, which saves a jump on every turn.
void Compiler::layout() {
    std::vector<Block*> hot, cold;
    for (Block* const block : blocks) (block->cold && block != blocks[0] ? cold : hot).push_back(block);
    for (size_t n = hot.size(); n-- > 1;) {
        Block* const head = hot[n];
        if (head->loop != head || head->last->op != Op::Branch || head->handler >= 0) continue;
        const auto inside = [&](const Block* block) {
            for (const Block* at = block; at && at->order >= head->order; at = at->idom) if (at == head) return block->depth >= head->depth;
            return false;
        };
        if (inside(head->after[0]) == inside(head->after[1])) continue;
        size_t end = n + 1;
        while (end < hot.size() && inside(hot[end])) end++;
        const Block* const last = hot[end - 1];
        if (end == n + 1 || last->last->op != Op::Jump || last->after[0] != head) continue;
        std::rotate(hot.begin() + long(n), hot.begin() + long(n) + 1, hot.begin() + long(end));
    }
    hot.insert(hot.end(), cold.begin(), cold.end());
    blocks = hot;
    for (size_t n = 0; n < blocks.size(); n++) blocks[n]->order = i32(n);
}

void Compiler::allocate() {
    // Moves on the way between two blocks need a place where nobody else comes by.
    const size_t count = blocks.size();
    for (size_t b = 0; b < count; b++) {
        Block* const block = blocks[b];
        if (block->after.size() < 2) continue;
        for (Block*& to : block->after) {
            if (to->before.size() < 2 || to->handler >= 0) continue;
            Block* const between = newBlock();
            between->region = block->last->op == Op::EnterTry ? to->region : block->region;
            between->cold = to->cold || block->cold;
            append(between, make(Op::Jump, K::None));
            *std::find(to->before.begin(), to->before.end(), block) = between;
            between->before.push_back(block);
            between->after.push_back(to);
            to = between;
        }
    }
    order();
    dominators();
    layout();
    Allocator(*this).run();
}

} // namespace clr
