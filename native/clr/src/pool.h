// Pages for what is made and thrown away again and again.
#pragma once
#include "base.h"

namespace clr {

constexpr size_t PAGE = 64 << 10;
void* takePage();                        // what was in it before is still there
void givePage(void* page);
void leavePool();                        // when a thread ends: what it kept to itself is for all again

} // namespace clr
