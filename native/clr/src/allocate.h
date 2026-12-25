// Which value is in which register, and when.
#pragma once
#include "ir.h"

namespace clr {

constexpr u8 REAL = 32;                  // numbers of the registers for reals start here
constexpr u32 CALLER_WHOLE = 0x9FFF;     // x0-x12 and x15; x13 and x14 are not ours on Windows
constexpr u32 CALLEE_WHOLE = 0x06780000; // x19-x22, x25, x26
constexpr u64 CALLER_SAVED = u64(CALLER_WHOLE) | 0xFFull << REAL;
constexpr u64 CALLEE_SAVED = u64(CALLEE_WHOLE) | 0xFF00ull << REAL;

struct Range { i32 from, to; };
struct Use { i32 at; bool must; };       // must: in a register

struct Interval {
    Ins* ins = nullptr;
    std::vector<Range> ranges;
    std::vector<Use> uses;
    Interval* next = nullptr;            // the part of the same value that comes after this one
    Interval* head = nullptr;
    i8 reg = -1;                         // none: it lies in memory, or is made again
    i8 hint = -1;
    Slot* slot = nullptr;                // of the head

    i32 start() const { return ranges.front().from; }
    i32 end() const { return ranges.back().to; }
    bool covers(i32 at) const {
        for (const Range& range : ranges) if (range.from <= at && at < range.to) return true;
        return false;
    }
};

inline bool madeAgain(const Ins* ins) { return ins->op == Op::Const || ins->op == Op::Sym || ins->op == Op::SlotAddr; }
Spot spotAt(const Ins* ins, i32 position);

// Calls each with what is really read when the instruction is done: contained ones hand on theirs.
template <class F> void eachRead(Ins* ins, F each) {
    eachInput(ins, [&](Ins*& input) {
        if (input->flags & CONTAINED) eachRead(input, each);
        else each(input);
    });
}

} // namespace clr
