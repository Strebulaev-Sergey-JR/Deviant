// Which register of the processor is used for what. Only the translator needs this.
#pragma once
#include <cstddef>

#include "a64.h"
#include "cpu.h"

namespace cpu {

// Where each register of the program lives.
constexpr Reg HOST[16] = {8, 0, 1, 27, 23, 29, 25, 26, 2, 3, 4, 5, 19, 20, 21, 22};
constexpr Reg COUNT = HOST[1], STACK = HOST[4], FRAME = HOST[5], SOURCE = HOST[6], DESTINATION = HOST[7];
constexpr Reg STATE = 28, PARITY = 24, ADJUST = 14;
// Free for each instruction. PLACE holds an address, or where to go on.
constexpr Reg T0 = 9, T1 = 10, T2 = 11, T3 = 12, T4 = 13, T5 = 15, T6 = 6, PLACE = 17;
// Where the calls that have not come back yet are noted down, the latest first: see State::returns.
constexpr Reg RETURNS = 7;
// Used by the small helpers, so no operand is ever kept in them.
constexpr Reg BRIEF = 16, FLAGS = 30;
constexpr Reg LINK = 30;  // the processor's own, for calls
constexpr Reg SP = 31;

// Of the vector registers the first 16 are the program's own. The next eight hold the numbers of
// the x87 unit, or those of MMX, which are the same eight places.
constexpr int MEDIA = 16;
constexpr int V0 = 24, V1 = 25, V2 = 26, V3 = 27;
// Results of single numbers wait here until somebody asks for the whole register.
constexpr int WAITING = 28, WAITERS = 4;
// 32-bit programs have only eight vector registers. The rest keeps whole numbers of 64 bits that
// went into the x87 unit, for it would round them.
constexpr int WHOLE = 8;

constexpr int logOf(int size) { return size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : size == 8 ? 3 : 4; }

constexpr int ENTRY_FRAME = 160;  // what lies on the processor's stack while code runs

// The calls are noted down in a ring of so many bytes. Its start is a multiple of twice that, so that
// one bit is set in all its addresses, and not in the one before it.
constexpr int RING = 4096;

#define FIELD(name) int(offsetof(State, name))

}  // namespace cpu
