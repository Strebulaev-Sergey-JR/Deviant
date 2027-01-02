// Objects that stand for something else: those of COM, whose methods are in a table of another
// program, and the proxies of remoting, whose methods are one function that a program gives.
#pragma once
#include "runtime.h"

namespace clr {

// Whether such an object is one of `cls`, which its own class does not tell.
bool standInIs(Object* object, Class* cls);
// What a method of an interface does on an object of `cls`; null when `cls` is no stand-in.
Method* standInMethod(Class* cls, Method* method);
bool isComObject(Object* object);
bool isProxy(Object* object);
// What Marshal.IsComObject and ReleaseComObject do: some class libraries were built to say that there
// is no COM, and are not asked.
i32 isComObjectCall(Object* object);
i32 releaseComObject(Object* object);
Object* comObjectFor(void* pointer);                 // the one object for it, as long as that lives
void* comInterfaceOf(Object* object, Class* wanted); // null when it does not have that interface
Object* comCreate(Class* cls);                       // a new object of a class of Windows, by its GUID
// The pointer of an object for one of its interfaces (or its IUnknown), counted once more for whoever gets it.
void* comPointerOf(Object* object, Class* wanted);
void comRelease(void* pointer);
void addStandInInternals();

} // namespace clr
