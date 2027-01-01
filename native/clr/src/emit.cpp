// The last step: instructions of the processor.
#include <algorithm>

#include "a64.h"
#include "allocate.h"
#include "helpers.h"

namespace clr {

namespace {

Cc conditionOf(Cond cond) {
    static constexpr Cc all[] = {Cc::Eq, Cc::Ne, Cc::Lt, Cc::Le, Cc::Gt, Cc::Ge, Cc::Lo, Cc::Ls, Cc::Hi, Cc::Hs,
        Cc::Eq, Cc::Ne, Cc::Mi, Cc::Ls, Cc::Gt, Cc::Ge, Cc::Lt, Cc::Le, Cc::Hi, Cc::Pl};
    return all[int(cond)];
}

struct Emitter {
    Compiler& c;
    Asm a;
    struct Jump { u32 at; u32 label; bool isShort; };
    std::vector<Jump> jumps;
    std::vector<u32> labels;             // the first ones are the blocks
    struct Way { u32 label; Exit exit; i32 il; i32 region; };
    std::vector<Way> ways;
    struct Aside { u32 label, back; i32 il, region; std::function<void()> work; };
    std::vector<Aside> asides;
    std::vector<Line> lines;
    struct Run { u32 start, end; i32 region; };
    std::vector<Run> runs;

    bool framed = false;
    u32 frame = 0, outgoing = 0;
    std::vector<u8> savedWhole, savedReal;
    u32 savedAt = 16;
    Slot* stackSlot = nullptr;
    const Block* block = nullptr;
    i32 at = 0;                          // the position of the instruction

    // A jump on a condition reaches a megabyte. In a method that may be longer it goes over a plain
    // jump, which reaches anywhere.
    bool far = false;
    static constexpr size_t MOST_NEAR = 12000;      // instructions, each of far less than 80 bytes

    explicit Emitter(Compiler& compiler) : c(compiler) {
        size_t count = 0;
        for (const Block* const block : c.blocks) for (const Ins* ins = block->first; ins; ins = ins->after) count++;
        far = count > MOST_NEAR;
    }

    u32 newLabel() { labels.push_back(~0u); return u32(labels.size() - 1); }
    void bind(u32 label) { labels[label] = a.here(); }
    void go(u32 label) { jumps.push_back({a.here(), label, false}); a.b(0); }
    void goIf(Cc cc, u32 label) {
        if (far) { a.bcc(inverse(cc), 8); return go(label); }
        jumps.push_back({a.here(), label, true});
        a.bcc(cc, 0);
    }
    void goIfZero(bool wide, bool nonzero, u8 reg, u32 label) {
        if (far) { a.cbz(wide, !nonzero, reg, 8); return go(label); }
        jumps.push_back({a.here(), label, true});
        a.cbz(wide, nonzero, reg, 0);
    }
    void line(i32 il) {
        if (lines.empty() || lines.back().il != il) lines.push_back({a.here(), il});
    }
    u32 exitTo(Exit exit, i32 il) {
        for (const Way& way : ways) if (way.exit == exit && way.il == il && way.region == block->region) return way.label;
        ways.push_back({newLabel(), exit, il, block->region});
        return ways.back().label;
    }
    // Rare work is put behind the code. It has to come back with all registers as they were.
    void aside(std::function<void()> work, u32 label, u32 back, i32 il) { asides.push_back({label, back, il, block->region, std::move(work)}); }

    // ---- Addresses

    void fix(decltype(Fix::how) how, SymKind kind, void* of, i64 plus, u8 size = 0) {
        Fix one{};
        one.how = how;
        one.size = size;
        one.kind = kind;
        one.at = a.here();
        one.of = of;
        one.plus = plus;
        c.fixes.push_back(one);
    }
    void address(u8 to, SymKind kind, void* of, i64 plus) {
        // Fields lie wherever there was memory for the books of their class.
        if (kind == SymKind::Raw || kind == SymKind::Words || kind == SymKind::FieldPtr) {
            fix(Fix::Whole, kind, of, plus);
            for (u32 n = 0; n < 4; n++) n ? a.movk(true, to, 0, n) : a.movz(true, to, 0);
            return;
        }
        fix(Fix::Page, kind, of, plus);
        a.adrp(to, 0);
        fix(Fix::Low, kind, of, plus);
        a.addImm(true, to, to, 0);
    }
    void callTo(SymKind kind, void* of) {
        fix(Fix::Branch, kind, of, 0);
        a.bl(0);
    }
    void addTo(u8 to, u8 from, i64 by) {
        if (fitsAdd(by)) { if (by || to != from) a.addImm(true, to, from, by); return; }
        a.mov(true, X16, u64(by));
        a.addReg(true, to, from, X16);
    }

    static i64 offsetOf(const Ins* slotAddress) { return static_cast<Slot*>(slotAddress->ref)->offset + slotAddress->imm; }

    void make(const Ins* what, u8 to) {
        const bool real = to >= REAL;
        if (what->op == Op::Const) {
            if (!real) return a.mov(what->kind == K::I64 || what->kind == K::F64, to, u64(what->imm));
            const bool wide = what->kind == K::F64;
            u32 field;
            if (what->imm == 0) return a.bitsToReal(wide, u8(to - REAL), ZR);
            if (smallReal(u64(what->imm), wide, field)) return a.fmovImm(wide, u8(to - REAL), field);
            a.mov(wide, X16, u64(what->imm));
            return a.bitsToReal(wide, u8(to - REAL), X16);
        }
        if (what->op == Op::SlotAddr) return addTo(to, FP, offsetOf(what));
        address(to, what->sym, what->ref, what->imm);
    }

    // ---- Moves

    i64 offsetOf(const Spot& spot) const {
        if (spot.where == Spot::Frame) return spot.made->interval->head->slot->offset;
        return spot.where == Spot::Incoming ? i64(frame) + spot.offset : spot.offset;
    }
    u8 baseOf(const Spot& spot) const { return spot.where == Spot::Outgoing || !framed ? SP : FP; }
    static u32 shiftOf(M mem) { return u32(__builtin_ctz(memorySize(mem))); }

    void memory(bool load, M mem, u8 reg, u8 base, i64 offset) {
        const u32 size = shiftOf(mem);
        if (!Asm::fitsAny(size, offset)) {
            const u8 helper = reg == X16 ? X17 : X16;
            a.mov(true, helper, u64(offset));
            if (base == SP) { fatal("the frame is too large for its arguments"); }
            a.addReg(true, helper, base, helper);
            base = helper;
            offset = 0;
        }
        const Asm::Way way = !load ? Asm::STORE : mem == M::I8 || mem == M::I16 ? Asm::LOAD_SIGNED_32 : Asm::LOAD;
        a.memory(size, way, reg & 31, base, offset, reg >= REAL);
    }
    void copy(M mem, u8 to, u8 from) {
        const bool wide = memorySize(mem) == 8;
        if (to == from) return;
        if (to >= REAL && from >= REAL) a.real1(Asm::FMOV, wide, u8(to - REAL), u8(from - REAL));
        else if (to >= REAL) a.bitsToReal(wide, u8(to - REAL), from);
        else if (from >= REAL) a.bitsToInt(wide, to, u8(from - REAL));
        else a.movReg(wide, to, from);
    }
    static M plain(M mem) { return mem < M::I32 ? M::I32 : mem; }

    void moves(std::vector<Move> all) {
        // What goes to memory leaves first, then registers change among themselves, then the free
        // ones are filled.
        for (const Move& move : all) {
            if (move.to.where == Spot::Register || move.from == move.to) continue;
            u8 with = X16;
            if (move.from.where == Spot::Register) with = move.from.number;
            else if (move.from.where == Spot::Again) {
                if (move.from.made->op == Op::Const && move.from.made->imm == 0) with = ZR;
                else if (move.from.made->op == Op::Const) a.mov(memorySize(move.mem) == 8, X16, u64(move.from.made->imm));
                else make(move.from.made, X16);
            } else {
                memory(true, memorySize(move.mem) == 8 ? M::I64 : M::I32, X16, baseOf(move.from), offsetOf(move.from));
            }
            const M mem = with >= REAL ? move.mem : memorySize(move.mem) == 8 ? M::I64 : M::I32;
            memory(false, mem, with, baseOf(move.to), offsetOf(move.to));
        }
        std::vector<Move> open;
        for (const Move& move : all) if (move.to.where == Spot::Register && move.from.where == Spot::Register && move.from.number != move.to.number) open.push_back(move);
        while (!open.empty()) {
            bool any = false;
            for (size_t n = 0; n < open.size(); n++) {
                bool needed = false;
                for (size_t k = 0; k < open.size(); k++) needed |= k != n && open[k].from.number == open[n].to.number;
                if (needed) continue;
                copy(plain(open[n].mem), open[n].to.number, open[n].from.number);
                open.erase(open.begin() + long(n));
                any = true;
                break;
            }
            if (any) continue;
            // A ring: one of them waits aside.
            const u8 first = open[0].from.number;
            copy(first >= REAL ? M::F64 : M::I64, X17, first);
            for (Move& move : open) if (move.from.number == first) move.from.number = X17;
        }
        for (const Move& move : all) {
            if (move.to.where != Spot::Register) continue;
            if (move.from.where == Spot::Again) make(move.from.made, move.to.number);
            else if (move.from.where == Spot::Frame || move.from.where == Spot::Incoming) memory(true, plain(move.mem), move.to.number, baseOf(move.from), offsetOf(move.from));
        }
    }

    // ---- Operands

    u8 in(const Ins* ins) {
        const Spot spot = spotAt(ins, at);
        if (spot.where != Spot::Register) fatal("v%u of %s has no register at %d\n%s", ins->id, nameOf(c.method).c_str(), at, c.print().c_str());
        return spot.number & 31;
    }
    u8 out(const Ins* ins) {
        const Spot spot = spotAt(ins, at + 2);
        if (spot.where != Spot::Register) fatal("v%u of %s has no register at %d", ins->id, nameOf(c.method).c_str(), at);
        return spot.number & 31;
    }
    static bool contained(const Ins* ins) { return ins->flags & CONTAINED; }

    Cc compare(const Ins* ins) {
        const Ins *const left = ins->in[0], *const right = ins->in[1];
        const bool wide = left->kind == K::I64 || left->kind == K::F64;
        if (isFloat(left->kind)) {
            if (contained(right)) a.fcmpZero(wide, in(left));
            else a.fcmp(wide, in(left), in(right));
        } else if (contained(right)) {
            a.cmpImm(wide, in(left), right->imm);
        } else {
            a.cmpReg(wide, in(left), in(right));
        }
        return conditionOf(ins->cond);
    }
    Cc test(const Ins* ins) {
        if (contained(ins)) return compare(ins);
        a.cmpImm(ins->kind == K::I64, in(ins), 0);
        return Cc::Ne;
    }

    // Where an access goes: a register and what is added to it.
    u8 base(const Ins* address, i64& offset) {
        if (!contained(address)) return in(address);
        offset += offsetOf(address);
        return FP;
    }
    // The address itself in a register, for the instructions that take nothing else.
    u8 exactly(const Ins* ins) {
        i64 offset = ins->imm;
        const u8 from = base(ins->in[0], offset);
        if (ins->in[1]) {
            if (ins->in[1]->kind == K::I32) a.addExtended(X17, from, in(ins->in[1]), false, ins->shift);
            else a.addReg(true, X17, from, in(ins->in[1]), ins->shift);
            if (offset) a.addImm(true, X17, X17, offset);
            return X17;
        }
        if (!offset) return from;
        if (fitsAdd(offset)) a.addImm(true, X17, from, offset);
        else { a.mov(true, X17, u64(offset)); a.addReg(true, X17, from, X17); }
        return X17;
    }
    void access(const Ins* ins, bool load, u8 reg) {
        const u32 size = shiftOf(ins->mem);
        const Ins* const address = ins->in[0];
        const Asm::Way way = !load ? Asm::STORE : ins->mem == M::I8 || ins->mem == M::I16 ? Asm::LOAD_SIGNED_32 : Asm::LOAD;
        const bool real = reg >= REAL;
        if (ins->in[1]) return a.memoryIndexed(size, way, reg & 31, in(address), in(ins->in[1]), ins->in[1]->kind == K::I32 ? 2 : 3, ins->shift != 0, real);
        if (contained(address) && address->op == Op::Sym) {
            const i64 plus = address->imm + ins->imm;
            fix(Fix::Page, address->sym, address->ref, plus);
            a.adrp(X17, 0);
            fix(Fix::Low, address->sym, address->ref, plus, u8(size + 1));
            a.memory(size, way, reg & 31, X17, 0, real);
            return;
        }
        i64 offset = ins->imm;
        const u8 from = base(address, offset);
        if (Asm::fitsAny(size, offset)) return a.memory(size, way, reg & 31, from, offset, real);
        a.mov(true, X17, u64(offset));
        a.memoryIndexed(size, way, reg & 31, from, X17, 3, false, real);
    }

    // ---- Rare work that comes back

    // A method without a frame of its own gets one for as long as it takes.
    void quiet(void* stub) {
        if (!framed) { a.stp(FP, LR, SP, -16, Asm::BEFORE); a.movSp(FP, SP); }
        callTo(SymKind::Raw, stub);
        if (!framed) a.ldp(FP, LR, SP, 16, Asm::AFTER);
    }

    void marked(const std::function<void()>& prepare, void* stub, i32 il) {
        const u32 slow = newLabel(), back = newLabel();
        a.ldr32(X16, THREAD_REGISTER, offsetof(Thread, marking));
        goIfZero(false, true, X16, slow);
        bind(back);
        aside([this, prepare, stub] { prepare(); quiet(stub); }, slow, back, il);
    }

    // ---- The instructions

    void arithmetic(const Ins* ins, u8 d) {
        const bool wide = ins->kind == K::I64;
        const Ins *const x = ins->in[0], *const y = ins->in[1];
        const bool add = ins->op == Op::Add;
        if (!contained(y)) return add ? a.addReg(wide, d, in(x), in(y)) : a.subReg(wide, d, in(x), in(y));
        switch (y->op) {
            case Op::Const: a.addImm(wide, d, in(x), add ? y->imm : -y->imm); return;
            case Op::Shl: {
                const u32 by = u32(y->in[1]->imm) & (wide ? 63 : 31);
                add ? a.addReg(wide, d, in(x), in(y->in[0]), by) : a.subReg(wide, d, in(x), in(y->in[0]), by);
                return;
            }
            case Op::Mul: add ? a.madd(wide, d, in(y->in[0]), in(y->in[1]), in(x)) : a.msub(wide, d, in(y->in[0]), in(y->in[1]), in(x)); return;
            default:
                if (add) return a.addExtended(d, in(x), in(y->in[0]), y->op == Op::Sext32, 0);
                a.put(0xCB200000 | u32(in(y->in[0])) << 16 | (y->op == Op::Sext32 ? 6u : 2u) << 13 | u32(in(x)) << 5 | d);
        }
    }

    void overflow(const Ins* ins, u8 d) {
        const bool wide = ins->kind == K::I64;
        const u8 x = in(ins->in[0]), y = in(ins->in[1]);
        const u32 way = exitTo(Exit::Overflow, ins->il);
        switch (ins->op) {
            case Op::AddOvf: a.addsReg(wide, d, x, y); goIf(Cc::Vs, way); return;
            case Op::AddOvfU: a.addsReg(wide, d, x, y); goIf(Cc::Hs, way); return;
            case Op::SubOvf: a.subsReg(wide, d, x, y); goIf(Cc::Vs, way); return;
            case Op::SubOvfU: a.subsReg(wide, d, x, y); goIf(Cc::Lo, way); return;
            case Op::MulOvf:
                if (!wide) {
                    a.smull(X16, x, y);
                    a.bits(true, true, X17, X16, 0, 31);
                    a.cmpReg(true, X16, X17);
                    goIf(Cc::Ne, way);
                    a.movReg(false, d, X16);
                    return;
                }
                a.smulh(X17, x, y);
                a.mul(true, X16, x, y);
                a.put(0xEB800000 | u32(X16) << 16 | 63u << 10 | u32(X17) << 5 | ZR);  // against the sign of the lower half
                goIf(Cc::Ne, way);
                a.movReg(true, d, X16);
                return;
            default:
                if (!wide) {
                    a.umull(X16, x, y);
                    a.shiftImm(Asm::LSR, true, X17, X16, 32);
                    goIfZero(true, true, X17, way);
                    a.movReg(false, d, X16);
                    return;
                }
                a.umulh(X17, x, y);
                goIfZero(true, true, X17, way);
                a.mul(true, d, x, y);
        }
    }

    void atomic(const Ins* ins, u8 d) {
        const u32 size = shiftOf(ins->mem);
        const bool wide = size == 3;
        const u8 address = in(ins->in[0]), value = in(ins->in[1]);
        const u32 again = newLabel(), done = newLabel();
        line(ins->il);
        bind(again);
        a.ldaxr(size, d, address);
        u8 store = value;
        if (ins->op == Op::AtomicAdd) { a.addReg(wide, X16, d, value); store = X16; }
        if (ins->op == Op::AtomicCompare) { a.cmpReg(wide, d, in(ins->in[2])); goIf(Cc::Ne, done); }
        a.stlxr(size, X17, store, address);
        goIfZero(false, true, X17, again);
        bind(done);
        a.dmb();
    }

    void newObject(const Ins* ins, u8 d) {
        Class* const cls = static_cast<Class*>(ins->ref);
        const u32 size = u32(alignUp(cls->size, 16));
        const u32 slow = newLabel(), back = newLabel();
        const auto make = [this, cls, d] {
            address(X17, SymKind::Table, cls, 0);
            quiet(stubs.allocate);
            a.movReg(true, d, X16);
        };
        line(ins->il);
        if (size > LARGEST_SMALL || cls->finalizer) return make();
        const i64 cache = i64(offsetof(Thread, caches)) + (cls->hasPointers ? SIZE_CLASSES : 0) * 16 + sizeClass(size) * 16;
        a.ldr(d, THREAD_REGISTER, cache);
        a.ldr(X17, THREAD_REGISTER, cache + 8);
        // An addition takes twelve bits, either as they are or shifted by as many.
        const u32 step = classSize(sizeClass(size));
        if (step < 0x1000) a.addImm(true, X16, d, step);
        else {
            a.addImm(true, X16, d, step & ~0xFFFu);
            if (step & 0xFFF) a.addImm(true, X16, X16, step & 0xFFF);
        }
        a.cmpReg(true, X16, X17);
        goIf(Cc::Hi, slow);
        a.str(X16, THREAD_REGISTER, cache);
        address(X17, SymKind::Table, cls, 0);
        a.str(X17, d);
        bind(back);
        aside(make, slow, back, ins->il);
    }

    void copyValue(const Ins* ins) {
        Class* const cls = static_cast<Class*>(ins->ref);
        i64 to = 0, from = 0;
        const u8 there = base(ins->in[0], to), here = base(ins->in[1], from);
        line(ins->il);
        u32 left = sizeOf(&cls->type), done = 0;
        for (; left >= 16 && to + done < 496 && from + done < 496 && !((to | from) & 7); left -= 16, done += 16) {
            a.ldp(X16, X17, here, i32(from + done));
            a.stp(X16, X17, there, i32(to + done));
        }
        for (const u32 size : {3u, 2u, 1u, 0u}) for (; left >= 1u << size; left -= 1u << size, done += 1u << size) {
            const M mem = size == 3 ? M::I64 : size == 2 ? M::I32 : size == 1 ? M::U16 : M::U8;
            memory(true, mem, X16, here, from + done);
            memory(false, mem, X16, there, to + done);
        }
        if (!cls->hasPointers || contained(ins->in[0])) return;
        marked([this, there, to, cls] {
            addTo(X16, there, to);
            address(X17, SymKind::ClassPtr, cls, 0);
        }, stubs.shadeRange, ins->il);
    }

    void zero(const Ins* ins) {
        i64 to = 0;
        const u8 there = base(ins->in[0], to);
        u32 left = u32(ins->imm), done = 0;
        for (; left >= 16 && to + done < 496 && !(to & 7); left -= 16, done += 16) a.stp(ZR, ZR, there, i32(to + done));
        for (const u32 size : {3u, 2u, 1u, 0u}) for (; left >= 1u << size; left -= 1u << size, done += 1u << size)
            memory(false, size == 3 ? M::I64 : size == 2 ? M::I32 : size == 1 ? M::U16 : M::U8, ZR, there, to + done);
    }

    static Spot spotOf(const Place& place, bool incoming) {
        if (place.where == Place::Stack) return {incoming ? Spot::Incoming : Spot::Outgoing, 0, i32(place.offset), nullptr};
        return {Spot::Register, u8(place.number + (place.where == Place::Floating ? REAL : 0)), 0, nullptr};
    }

    void call(const Ins* ins) {
        const CallInfo& info = *ins->call;
        std::vector<Move> all;
        for (size_t n = 0; n < ins->list->size(); n++) {
            const Ins* const value = (*ins->list)[n];
            Spot from = spotAt(value, at);
            if (from.where == Spot::Frame) {
                // It may still be in the register it had until now.
                for (const Interval* part = value->interval; part; part = part->next) {
                    if (part->reg < 0 || part->ranges.empty() || part->end() != at || block->from == at) continue;
                    bool lost = false;
                    for (const auto& [place, move] : c.between) lost |= place == at && move.to.where == Spot::Register && move.to.number == u8(part->reg);
                    if (!lost) from = {Spot::Register, u8(part->reg), 0, nullptr};
                }
            }
            all.push_back({from, spotOf(info.places[n], false), info.places[n].mem});
        }
        constexpr u8 TARGET = 9;
        if (info.how == CallInfo::Pointer || info.how == CallInfo::Foreign) all.push_back({spotAt(ins->in[0], at), {Spot::Register, TARGET, 0, nullptr}, M::I64});
        moves(all);
        line(ins->il);
        switch (info.how) {
            case CallInfo::Direct: callTo(SymKind::Entry, info.method); break;
            case CallInfo::Help: callTo(SymKind::Raw, veneer(info.help)); break;
            case CallInfo::Virtual:
                c.asked.push_back(info.method);
                a.ldr(TARGET, 0);
                a.ldr(TARGET, TARGET, i64(offsetof(VTable, slots)) + info.method->slot * 8);
                a.blr(TARGET);
                break;
            case CallInfo::Interface:
                c.asked.push_back(info.method);
                a.ldr(TARGET, 0);
                address(X17, SymKind::MethodPtr, info.method, 0);
                a.ldr(TARGET, TARGET, (i64(interfaceSlot(info.method)) - INTERFACE_SLOTS) * 8);
                a.blr(TARGET);
                break;
            case CallInfo::Foreign:
                // The emulator knows a return from x64 code by the instruction in front of it.
                a.ldr(X16, THREAD_REGISTER, offsetof(Thread, foreignCall));
                a.blr(X16);
                break;
            default: a.blr(TARGET); break;
        }
        std::vector<Move> back;
        for (size_t n = 0; n < info.results.size(); n++) {
            const Ins* const result = info.results[n];
            if (!result->interval) continue;
            back.push_back({spotOf(info.resultPlaces[n], false), spotAt(result, at + 2), plain(info.resultPlaces[n].mem)});
        }
        moves(back);
        for (const Ins* const result : info.results) keep(result);
    }

    // A value that is wanted from memory later goes there as soon as it is made.
    void keep(const Ins* ins) {
        if (!ins->interval || !ins->interval->slot || madeAgain(ins)) return;
        const Spot spot = spotAt(ins, (ins->op == Op::Phi || ins->op == Op::Param ? block->from : at) + (ins->op == Op::Phi ? 0 : 2));
        if (spot.where != Spot::Register) return;
        const M mem = ins->kind == K::I32 ? M::I32 : ins->kind == K::I64 ? M::I64 : ins->kind == K::F32 ? M::F32 : M::F64;
        memory(false, mem, spot.number, FP, ins->interval->slot->offset);
    }

    // ---- Its own frame

    void leave() {
        if (!framed) return;
        if (outgoing || c.usesStack || !c.regions.empty()) a.movSp(SP, FP);
        restore();
        if (frame <= 504) { a.ldp(FP, LR, SP, i32(frame), Asm::AFTER); return; }
        a.ldp(FP, LR, SP, 0);
        grow(i64(frame));
    }
    void grow(i64 by) {
        if (fitsAdd(by)) return a.addImm(true, SP, SP, by);
        // Two steps reach far enough for any frame.
        const i64 low = by % 4096;
        a.addImm(true, SP, SP, by - low);
        if (low) a.addImm(true, SP, SP, low);
    }
    void eachSaved(const std::function<void(u8, u8, i32, bool)>& each) {
        i32 place = 16;
        for (const bool real : {false, true}) {
            const std::vector<u8>& all = real ? savedReal : savedWhole;
            for (size_t n = 0; n < all.size(); n += 2, place += 16) each(all[n], n + 1 < all.size() ? all[n + 1] : u8(ZR), place, real);
        }
    }
    void restore() {
        eachSaved([&](u8 x, u8 y, i32 place, bool real) {
            if (y != ZR) a.pair(true, x, y, SP, place, Asm::OFFSET, real);
            else a.memory(3, Asm::LOAD, x, SP, place, real);
        });
    }
    void begin() {
        if (!framed) return;
        if (frame <= 512) {
            a.stp(FP, LR, SP, -i32(frame), Asm::BEFORE);
        } else {
            // The system gives the stack page by page, and wants each to be touched in its turn.
            i64 left = frame;
            for (; left > 4096; left -= 4096) { a.addImm(true, SP, SP, -4096); a.str(ZR, SP); }
            a.addImm(true, SP, SP, -left);
            a.stp(FP, LR, SP, 0);
        }
        a.movSp(FP, SP);
        eachSaved([&](u8 x, u8 y, i32 place, bool real) {
            if (y != ZR) a.pair(false, x, y, SP, place, Asm::OFFSET, real);
            else a.memory(3, Asm::STORE, x, SP, place, real);
        });
        if (outgoing) grow(-i64(outgoing));
        if (stackSlot) { a.movSp(X16, SP); a.str(X16, FP, stackSlot->offset); }
    }

    void placeSlots() {
        std::vector<Slot*> used;
        const auto want = [&](Slot* slot) { if (slot && slot->offset == -1) { slot->offset = 0; used.push_back(slot); } };
        bool calls = false;
        const std::function<void(const Ins*)> look = [&](const Ins* ins) {
            if (ins->op == Op::SlotAddr) want(static_cast<Slot*>(ins->ref));
            if (ins->interval) want(ins->interval->slot);
            for (const Ins* const input : ins->in) if (input && (input->flags & CONTAINED)) look(input);
        };
        for (const Block* const each : c.blocks) for (const Ins* ins = each->first; ins; ins = ins->after) {
            if (!(ins->flags & CONTAINED)) look(ins);
            calls |= ins->op == Op::Call || ins->op == Op::LocAlloc;
            if (ins->op == Op::Call) outgoing = std::max(outgoing, ins->call->stack);
        }
        for (const Handler* const handler : c.handlers) if (handler->entry || handler->filter) want(handler->back);
        if (c.usesStack) want(stackSlot = c.newSlot(8, 8));
        u64 saved = c.used & CALLEE_SAVED;
        if (!c.regions.empty()) saved = CALLEE_SAVED;
        for (u8 reg = 0; reg < 64; reg++) if (saved >> reg & 1) (reg >= REAL ? savedReal : savedWhole).push_back(u8(reg & 31));
        framed = calls || !used.empty() || saved || !c.regions.empty();
        if (!framed) return;
        u32 size = 16 + u32((savedWhole.size() + 1) / 2 + (savedReal.size() + 1) / 2) * 16;
        std::stable_sort(used.begin(), used.end(), [](const Slot* x, const Slot* y) { return x->size < y->size; });
        for (Slot* const slot : used) {
            size = u32(alignUp(size, std::min(slot->align, 16u)));
            slot->offset = i32(size);
            size += slot->size;
        }
        frame = u32(alignUp(size, 16));
    }

    // ---- The blocks

    const Block* target(const Block* to) const {
        // Blocks that only lead on are left out.
        for (int n = 0; n < 16; n++) {
            if (to->first != to->last || to->last->op != Op::Jump || !to->arriving.empty() || !to->leaving.empty() || to->handler >= 0 || to->after[0] == to) break;
            to = to->after[0];
        }
        return to;
    }
    void jumpTo(const Block* to, const Block* next) {
        to = target(to);
        if (to != next) go(u32(to->order));
    }

    void one(const Ins* ins, const Block* next) {
        const bool wide = ins->kind == K::I64 || ins->kind == K::F64;
        const Ins *const x = ins->in[0], *const y = ins->in[1];
        const u8 d = ins->interval && ins->op != Op::Call && ins->op != Op::HandlerEntry ? out(ins) : u8(ZR);
        switch (ins->op) {
            case Op::Nop: if (x) { const bool real = isFloat(ins->kind); copy(wide ? M::I64 : M::I32, u8(d + (real ? REAL : 0)), u8(in(x) + (real ? REAL : 0))); } break;
            case Op::Const: case Op::Sym: case Op::SlotAddr: make(ins, u8(d + (isFloat(ins->kind) ? REAL : 0))); break;
            case Op::Add: case Op::Sub: arithmetic(ins, d); break;
            case Op::Mul: a.mul(wide, d, in(x), in(y)); break;
            case Op::Div: a.divide(wide, true, d, in(x), in(y)); break;
            case Op::DivU: a.divide(wide, false, d, in(x), in(y)); break;
            case Op::Rem: case Op::RemU:
                a.divide(wide, ins->op == Op::Rem, X16, in(x), in(y));
                a.msub(wide, d, X16, in(y), in(x));
                break;
            case Op::And: case Op::Or: case Op::Xor: {
                const Asm::Logic op = ins->op == Op::And ? Asm::AND : ins->op == Op::Or ? Asm::ORR : Asm::EOR;
                if (!contained(y)) { a.logicReg(op, wide, d, in(x), in(y)); break; }
                u32 field = 0;
                bitPattern(u64(y->imm), wide, field);
                a.logicImm(op, wide, d, in(x), field);
                break;
            }
            case Op::Shl: case Op::Shr: case Op::ShrU: {
                const Asm::Turn op = ins->op == Op::Shl ? Asm::LSL : ins->op == Op::Shr ? Asm::ASR : Asm::LSR;
                if (contained(y)) a.shiftImm(op, wide, d, in(x), u32(y->imm));
                else a.shiftReg(op, wide, d, in(x), in(y));
                break;
            }
            case Op::Neg: a.subReg(wide, d, ZR, in(x)); break;
            case Op::Not: a.notReg(wide, d, in(x)); break;
            case Op::MulHigh: a.smulh(d, in(x), in(y)); break;
            case Op::AddOvf: case Op::SubOvf: case Op::MulOvf: case Op::AddOvfU: case Op::SubOvfU: case Op::MulOvfU: overflow(ins, d); break;
            case Op::Sext8: a.bits(true, false, d, in(x), 0, 7); break;
            case Op::Sext16: a.bits(true, false, d, in(x), 0, 15); break;
            case Op::Zext8: a.bits(false, false, d, in(x), 0, 7); break;
            case Op::Zext16: a.bits(false, false, d, in(x), 0, 15); break;
            case Op::Sext32: a.bits(true, true, d, in(x), 0, 31); break;
            case Op::Zext32: case Op::Trunc: a.movReg(false, d, in(x)); break;
            case Op::IntToF: a.toReal(true, wide, x->kind == K::I64, d, in(x)); break;
            case Op::UIntToF: a.toReal(false, wide, x->kind == K::I64, d, in(x)); break;
            case Op::FToInt: a.toInt(true, x->kind == K::F64, wide, d, in(x)); break;
            case Op::FToUInt: a.toInt(false, x->kind == K::F64, wide, d, in(x)); break;
            case Op::FToF: a.fcvt(wide, d, in(x)); break;
            case Op::Bits: isFloat(ins->kind) ? a.bitsToReal(wide, d, in(x)) : a.bitsToInt(wide, d, in(x)); break;
            case Op::FAdd: a.real2(Asm::FADD, wide, d, in(x), in(y)); break;
            case Op::FSub: a.real2(Asm::FSUB, wide, d, in(x), in(y)); break;
            case Op::FMul: a.real2(Asm::FMUL, wide, d, in(x), in(y)); break;
            case Op::FDiv: a.real2(Asm::FDIV, wide, d, in(x), in(y)); break;
            case Op::FNeg: a.real1(Asm::FNEG, wide, d, in(x)); break;
            case Op::FAbs: a.real1(Asm::FABS, wide, d, in(x)); break;
            case Op::FSqrt: a.real1(Asm::FSQRT, wide, d, in(x)); break;
            case Op::FFloor: a.real1(Asm::FRINTM, wide, d, in(x)); break;
            case Op::FCeil: a.real1(Asm::FRINTP, wide, d, in(x)); break;
            case Op::FTrunc: a.real1(Asm::FRINTZ, wide, d, in(x)); break;
            case Op::FRound: a.real1(Asm::FRINTN, wide, d, in(x)); break;
            case Op::Cmp: a.set(d, compare(ins)); break;
            case Op::Select: {
                const Cc cc = test(x);
                if (isFloat(ins->kind)) a.fcsel(wide, d, in(y), in(ins->in[2]), cc);
                else a.select(wide, d, in(y), in(ins->in[2]), cc);
                break;
            }
            case Op::Check: goIf(compare(ins), exitTo(ins->exit, ins->il)); break;
            case Op::Load: {
                if (ins->flags & MAY_BE_NULL) line(ins->il);
                const u8 reg = u8(d + (isFloat(ins->kind) && ins->interval ? REAL : 0));
                if (!(ins->flags & ORDERED)) { access(ins, true, reg); break; }
                const u8 from = exactly(ins);
                const u8 to = reg >= REAL ? u8(X16) : reg;
                a.ldar(shiftOf(ins->mem), to, from);
                if (reg >= REAL) a.bitsToReal(wide, d, X16);
                if (ins->mem == M::I8 || ins->mem == M::I16) a.bits(true, false, d, d, 0, ins->mem == M::I8 ? 7 : 15);
                break;
            }
            case Op::Store: {
                if (ins->flags & MAY_BE_NULL) line(ins->il);
                const Ins* const value = ins->in[2];
                u8 reg = contained(value) ? u8(ZR) : u8(in(value) + (isFloat(value->kind) ? REAL : 0));
                if (!(ins->flags & ORDERED)) { access(ins, false, reg); break; }
                const u8 to = exactly(ins);
                if (reg >= REAL) { a.bitsToInt(value->kind == K::F64, X16, u8(reg - REAL)); reg = X16; }
                a.stlr(shiftOf(ins->mem), reg, to);
                break;
            }
            case Op::StoreRef: {
                if (ins->flags & MAY_BE_NULL) line(ins->il);
                const Ins* const value = ins->in[2];
                if (contained(value)) { access(ins, false, ZR); break; }
                const u8 reg = in(value);
                if ((ins->flags & FRESH) && !(ins->flags & ORDERED)) access(ins, false, reg);
                else a.stlr(3, reg, exactly(ins));
                marked([this, reg] { a.movReg(true, X16, reg); }, stubs.shade, ins->il);
                break;
            }
            case Op::Copy: copyValue(ins); break;
            case Op::Zero: zero(ins); break;
            case Op::NullCheck: line(ins->il); a.memory(0, Asm::LOAD, ZR, in(x), 0); break;
            case Op::Fence: a.dmb(); break;
            case Op::AtomicExchange: case Op::AtomicCompare: case Op::AtomicAdd: atomic(ins, d); break;
            case Op::New: newObject(ins, d); break;
            case Op::InitClass: {
                const u32 slow = newLabel(), back = newLabel();
                address(X17, SymKind::ClassPtr, ins->ref, 0);
                a.addImm(true, X16, X17, i64(offsetof(Class, init)));
                a.ldar(0, X16, X16);
                a.cmpImm(false, X16, i64(Init::Done));
                goIf(Cc::Ne, slow);
                bind(back);
                aside([this] { quiet(stubs.init); }, slow, back, ins->il);
                break;
            }
            case Op::LocAlloc: {
                const u32 again = newLabel(), done = newLabel();
                u32 field = 0;
                bitPattern(~15ull, true, field);
                a.addImm(true, X16, in(x), 15);
                a.logicImm(Asm::AND, true, X16, X16, field);
                if (outgoing) grow(outgoing);
                bind(again);
                goIfZero(true, false, X16, done);
                a.stp(ZR, ZR, SP, -16, Asm::BEFORE);
                a.addImm(true, X16, X16, -16);
                go(again);
                bind(done);
                a.movSp(d, SP);
                if (outgoing) grow(-i64(outgoing));
                a.movSp(X16, SP);
                a.str(X16, FP, stackSlot->offset);
                break;
            }
            case Op::Call: call(ins); return;
            case Op::HandlerEntry: {
                const Handler* const handler = static_cast<Handler*>(ins->ref);
                if (handler->clause.kind == CLAUSE_FINALLY || handler->clause.kind == CLAUSE_FAULT || block->isFilter) a.str(LR, FP, handler->back->offset);
                if (ins->interval) moves({{{Spot::Register, 0, 0, nullptr}, spotAt(ins, at + 2), M::I64}});
                break;
            }
            case Op::Jump: case Op::EnterTry: jumpTo(block->after[0], next); return;
            case Op::Branch: {
                const Block *const yes = target(block->after[0]), *const no = target(block->after[1]);
                if (yes == no) { jumpTo(yes, next); return; }
                // Whether something is there needs no comparison.
                const Ins* const what = contained(x) ? x->in[0] : x;
                const bool plain = !contained(x) || (!isFloat(what->kind) && contained(x->in[1]) && x->in[1]->imm == 0 && (x->cond == Cond::Eq || x->cond == Cond::Ne));
                if (plain) {
                    bool nonzero = !contained(x) || x->cond == Cond::Ne;
                    const Block* to = yes;
                    if (yes == next) { nonzero = !nonzero; to = no; }
                    goIfZero(what->kind == K::I64, nonzero, in(what), u32(to->order));
                    if (to == yes) jumpTo(no, next);
                    return;
                }
                const Cc cc = compare(x);
                if (yes == next) { goIf(inverse(cc), u32(no->order)); return; }
                goIf(cc, u32(yes->order));
                jumpTo(no, next);
                return;
            }
            case Op::Switch: {
                const u32 count = u32(ins->imm);
                if (fitsAdd(count)) a.cmpImm(false, in(x), count);
                else { a.mov(false, X16, count); a.cmpReg(false, in(x), X16); }
                goIf(Cc::Hs, u32(target(block->after[count])->order));
                a.adr(X16, 16);
                a.memoryIndexed(2, Asm::LOAD, X17, X16, in(x), 2, true);
                a.addExtended(X16, X16, X17, true, 0);
                a.br(X16);
                const u32 table = a.here();
                for (u32 n = 0; n < count; n++) { tables.push_back({a.here(), table, u32(target(block->after[n])->order)}); a.put(0); }
                return;
            }
            case Op::Return: {
                std::vector<Move> all;
                for (size_t n = 0; n < ins->list->size(); n++) all.push_back({spotAt((*ins->list)[n], at), spotOf(ins->call->places[n], false), ins->call->places[n].mem});
                moves(all);
                leave();
                a.ret();
                return;
            }
            case Op::CallFinally: {
                const Handler* const handler = static_cast<Handler*>(ins->ref);
                line(ins->il);
                jumps.push_back({a.here(), u32(handler->entry->order), false});
                a.bl(0);
                if (ins->alias) jumpTo(static_cast<const Block*>(ins->alias), next);
                else a.brk(1);
                return;
            }
            case Op::EndFinally: a.ldr(LR, FP, static_cast<Handler*>(ins->ref)->back->offset); a.ret(); return;
            case Op::EndFilter: {
                a.movReg(false, X16, in(x));
                a.movReg(false, 0, X16);
                a.ldr(LR, FP, static_cast<Handler*>(ins->ref)->back->offset);
                a.ret();
                return;
            }
            case Op::Unreachable: a.brk(1); return;
            default: fatal("an instruction that cannot be written: %d", int(ins->op));
        }
        keep(ins);
    }
    struct Table { u32 at, from, label; };
    std::vector<Table> tables;

    Code* run() {
        placeSlots();
        labels.assign(c.blocks.size(), ~0u);
        begin();
        size_t moved = 0;
        for (size_t b = 0; b < c.blocks.size(); b++) {
            block = c.blocks[b];
            // The next one that has anything in it.
            const Block* next = nullptr;
            for (size_t n = b + 1; n < c.blocks.size() && !next; n++) if (target(c.blocks[n]) == c.blocks[n]) next = c.blocks[n];
            const u32 start = a.here();
            bind(u32(b));
            if (b && target(block) != block) continue;
            at = block->from;
            if (b == 0) comeIn();
            moves(block->arriving);
            for (const Ins* ins = block->first; ins; ins = ins->after) {
                if (ins->op == Op::Phi) { keep(ins); continue; }
                if (ins->op == Op::Param || ins->op == Op::Result || (ins->flags & CONTAINED)) continue;
                at = ins->position;
                std::vector<Move> here;
                for (; moved < c.between.size() && c.between[moved].first <= at; moved++) if (c.between[moved].first == at) here.push_back(c.between[moved].second);
                if (!here.empty()) moves(here);
                if (ins == block->last && !block->leaving.empty()) moves(block->leaving);
                one(ins, next);
            }
            if (runs.empty() || runs.back().region != block->region) runs.push_back({start, a.here(), block->region});
            else runs.back().end = a.here();
        }
        for (size_t n = 0; n < asides.size(); n++) {
            const Aside aside = asides[n];
            const u32 start = a.here();
            bind(aside.label);
            line(aside.il);
            aside.work();
            go(aside.back);
            runs.push_back({start, a.here(), aside.region});
        }
        for (const Way& way : ways) {
            const u32 start = a.here();
            bind(way.label);
            line(way.il);
            if (!framed) { a.stp(FP, LR, SP, -16, Asm::BEFORE); a.movSp(FP, SP); }
            void* const to[] = {stubs.throwIndex, stubs.throwNull, stubs.throwDivide, stubs.throwOverflow, stubs.throwOverflow};
            callTo(SymKind::Raw, to[int(way.exit)]);
            runs.push_back({start, a.here(), way.region});
        }
        for (const Jump& jump : jumps) {
            const i32 by = i32(labels[jump.label]) - i32(jump.at);
            u32& word = a.words[jump.at / 4];
            if (labels[jump.label] == ~0u) fatal("a jump to nowhere in %s", nameOf(c.method).c_str());
            if (jump.isShort && (by >= 1 << 20 || by < -(1 << 20))) fatal("a jump too far in %s", nameOf(c.method).c_str());
            word |= jump.isShort ? (u32(by >> 2) & 0x7FFFF) << 5 : u32(by >> 2) & 0x3FFFFFF;
        }
        for (const Table& table : tables) a.words[table.at / 4] = labels[table.label] - table.from;
        // A mod loader writes a jump of four instructions over the beginning of a method, which may
        // not reach into the next one.
        while (a.here() < 16) a.brk(0);
        return finish();
    }

    // What the caller gave goes to where it is wanted.
    void comeIn() {
        std::vector<Move> all;
        for (const Ins* ins = block->first; ins; ins = ins->after) {
            if (ins->op != Op::Param || !ins->interval) continue;
            const Place& place = *static_cast<const Place*>(ins->ref);
            all.push_back({spotOf(place, true), spotAt(ins, at + 2), place.where == Place::Stack ? place.mem : plain(place.mem)});
        }
        moves(all);
        for (const Ins* ins = block->first; ins; ins = ins->after) if (ins->op == Op::Param) keep(ins);
    }

    Code* finish() {
        auto* const code = new Code();
        code->method = c.method;
        code->size = a.here();
        code->frame = framed ? frame : 0;
        code->outgoing = outgoing;
        code->stackSlot = stackSlot ? stackSlot->offset : -1;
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
        c.words = std::move(a.words);
        return code;
    }
};

} // namespace

Code* Compiler::emit() { return Emitter{*this}.run(); }

} // namespace clr
