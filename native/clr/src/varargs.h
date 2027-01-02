// Methods that take arguments of any number (__arglist, for C++ mostly). The ones behind the fixed
// are written down by the caller, each with its type (as a TypedReference has it), and the method
// asks where that is when it begins.
#pragma once
#include "runtime.h"

namespace clr {

struct Variable { Type* type; void* at; Class* cls; };          // one of them
struct Variables { uptr count; Variable all[1]; };

void handVariables(Variables* of);      // right before the call
Variables* takeVariables();             // first thing in the method
void addVariableInternals();

} // namespace clr
