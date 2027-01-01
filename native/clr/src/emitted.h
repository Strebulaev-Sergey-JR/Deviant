// Assemblies a program puts together while it runs (System.Reflection.Emit.AssemblyBuilder and its
// types), as XmlSerializer does. The class library keeps what was said about them; a type becomes
// one of the engine's when it is created. Its methods are read like those of a DynamicMethod.
#pragma once
#include "runtime.h"

namespace clr {

// The type a TypeBuilder stands for, created or not; null for any other object.
Type* emittedType(Object* builder);
void addEmittedInternals();

} // namespace clr
