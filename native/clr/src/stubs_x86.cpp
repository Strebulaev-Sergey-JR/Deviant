// The pieces of machine code for x86. See backend.h and code.h.
#include "backend.h"

#if CLR_X86
namespace clr {

void makeStubs() { startCode(); fatal("there are no x86 stubs yet"); }
void* specialCode(Method*) { return nullptr; }
void* delegateEntry(const Shape&, bool) { return nullptr; }
void* veneer(void* function) { return function; }
void* behindVeneer(void*) { return nullptr; }
void* callbackPiece(const void*, void*, void*) { return nullptr; }
void* entryOf(Method*) { return nullptr; }
void* unboxingEntryOf(Method*) { return nullptr; }
void settle(u32*, u8*, const std::vector<Fix>&, const std::vector<u64>&) {}
void redirect(Method*, void*) {}

} // namespace clr
#endif
