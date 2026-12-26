// What the libraries for 32-bit and for 64-bit programs share.
#pragma once
#include "../cpu.h"
#include "modules.h"
#include "nt.h"
#include "pages.h"
#include "places.h"
#include "watch.h"

namespace cpu {

Machine& machine();
Pages& pages();
Modules& modules();
Places& places();
Watch& watch();
bool begin(bool wide, bool (*foreign)(void*, uint64_t) = nullptr, const void* leave = nullptr);

// What programs are told about the processor.
bool hasFeature(uint32_t feature);
void describe(void* information, uint16_t architecture);

// The program itself changes memory there.
void changed(const void* at, uint64_t size);
// It changes how the memory may be used: this is called before that and after it.
void protecting(const void* at, uint64_t size, bool after);
// After a failed write. True if it only failed because of code that was translated, and can be tried again.
bool release(uint64_t address);
// The same for all the memory that was mapped or taken together with an address.
void allChanged(const void* at);
// Only the code there is new. Without an address, all of it.
void forgetCode(const void* at, uint64_t size);
// Tells which instruction it was that the translator does not know.
void complain(uint64_t pc);

}  // namespace cpu
