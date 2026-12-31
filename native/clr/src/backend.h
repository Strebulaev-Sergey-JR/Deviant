// What the part of the compiler that knows the processor has to give, and what it gets for that.
// ARM64: emit.cpp, lower.cpp, allocate.cpp and code_a64.cpp. x86: emit_x86.cpp, helpers_x86.cpp and
// stubs_x86.cpp. Frames, calls, stubs and exceptions of x86 are described in code.h.
#pragma once
#include <mutex>

#include "ir.h"

namespace clr {

// ---- To be given (also everything that code.h declares after `Stubs`: stubs, makeStubs,
// specialCode, delegateEntry, veneer, behindVeneer, callbackPiece; and of runtime.h entryOf and
// unboxingEntryOf)

// Machine code for a method that was imported, ordered and has its dominators, or null with
// compiler.failure. ARM64 runs its passes first. x86 goes straight to Compiler::emit()
// (emit_x86.cpp): no promote/optimize/lower/allocate, so there are no phis, nothing is CONTAINED,
// no Slot has an offset yet, and every value lives in a stack slot (64 bits as two words).
// emit() fills compiler.words (bytes, padded with int3) and compiler.fixes, and gives a Code from
// `new` with size, frame, outgoing, stackSlot, guarded and lines, whose arrays stay with the
// compiler's arena.
Code* generate(Compiler& compiler);
std::vector<u64> addressesOf(const std::vector<Fix>& fixes);   // given by code.cpp
// Writes the addresses into the code, which will lie at `start` (`words` is still a copy of it).
void settle(u32* words, u8* start, const std::vector<Fix>& fixes, const std::vector<u64>& addresses);
// method->stub, if there is one, goes to `code` from now on; done in one piece.
void redirect(Method* method, void* code);

// ---- Given by code.cpp

extern std::recursive_mutex codeLock;
extern std::unordered_map<void*, Method*> owners;   // of stubs and unboxing pieces, for methodAt
extern std::vector<sys::FramedCode> framedPieces;   // under codeLock
void startCode();                                   // first thing in makeStubs
u8* placePiece(const void* code, size_t size, u32 frame = 0);
void* compileFor(Method* method);                   // what stubs.compile calls; raises when it cannot

} // namespace clr
