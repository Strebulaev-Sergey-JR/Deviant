// Methods a program writes while it runs (System.Reflection.Emit.DynamicMethod). What an instruction
// means by a number is an object the program gave, not a row of a file.
#pragma once
#include "runtime.h"

namespace clr {

struct Written {
    std::vector<u8> code;
    std::vector<Type*> locals;
    std::vector<Clause> clauses;         // the caught type is the number of an object as well
    std::vector<Object*> objects;
    Object* object(u32 token) const { return token && token <= objects.size() ? objects[token - 1] : nullptr; }
};
Sig* signatureFrom(Object* helper);      // SignatureHelper, for calls by an address
inline const Written* writtenOf(const Method* method) { return method->special == Special::Written ? static_cast<const Written*>(method->extra) : nullptr; }

void addWrittenInternals();

} // namespace clr
