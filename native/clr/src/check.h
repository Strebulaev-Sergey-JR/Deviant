// Whether everything in some assemblies can be compiled, and which functions they miss.
#pragma once
#include "types.h"

namespace clr {

struct Report {
    u32 compiled = 0;
    Method* now = nullptr;                  // the one that is looked at
    std::vector<std::string> failed;        // methods with the reason
    std::vector<std::string> absent;        // functions of the engine that are not there
};
void compileAll(Assembly* assembly, Report& report);

} // namespace clr
