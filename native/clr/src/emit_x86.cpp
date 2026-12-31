// The last step for x86: every value of the IR in a slot of its own. See backend.h and code.h.
#include "backend.h"

#if CLR_X86
namespace clr {

Code* generate(Compiler& compiler) { return compiler.emit(); }

Code* Compiler::emit() {
    failure = "there is no x86 backend yet";
    return nullptr;
}

} // namespace clr
#endif
