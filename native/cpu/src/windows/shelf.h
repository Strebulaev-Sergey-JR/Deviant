// The files with translated code that is kept: one for each library and program that is loaded.
#pragma once
#include "../kept.h"
#include "nt.h"

namespace cpu::shelf {

void begin(const Options& options);
// Before something at `pc` is translated, and with no lock held: opens what is kept of the library
// there if that has not happened yet, and writes down what is new now and then.
void meet(uint64_t pc);
// What is known of the library there. Only while the machine is locked.
Book* bookOf(uint64_t pc);
// The library there is about to go.
void close(const void* at);
// The process ends. `process` is what Windows was asked to end.
void end(HANDLE process);

}  // namespace cpu::shelf
