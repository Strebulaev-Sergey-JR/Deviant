#pragma once
#include <cstdint>

namespace cpu {

struct State;

// Held for a change that lies across two parts of 16 bytes. Translated code takes it as well.
extern uint32_t unevenLock;

// Puts `next` where `old` is, if that is still there, with no other thread in between.
bool swapUneven(uint64_t at, uint32_t size, uint64_t old, uint64_t next);

constexpr int NOT_DONE = -1, NOTHING_CHANGED = 32;

// Does what an instruction of ARM code was meant to do that the processor refused for its address.
// `x` are the registers, with the stack as the last. Gives back the number of the one that changed.
int doUneven(State& state, uint32_t instruction, uint64_t (&x)[32]);

}  // namespace cpu
