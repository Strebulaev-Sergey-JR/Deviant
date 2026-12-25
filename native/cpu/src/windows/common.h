// What the libraries for 32-bit and for 64-bit programs share.
#pragma once
#include "../cpu.h"
#include "nt.h"
#include "pages.h"

namespace cpu {

Machine& machine();
Pages& pages();
bool begin(bool wide, bool (*foreign)(void*, uint64_t) = nullptr, const void* leave = nullptr);

// What programs are told about the processor.
bool hasFeature(uint32_t feature);
void describe(void* information, uint16_t architecture);

// The program itself changes memory there, or how it may be used.
void changed(const void* at, uint64_t size);
// The same for all the memory that was mapped or taken together with an address.
void allChanged(const void* at);
// Only the code there is new. Without an address, all of it.
void forgetCode(const void* at, uint64_t size);
// Tells which instruction it was that the translator does not know.
void complain(uint64_t pc);

}  // namespace cpu
