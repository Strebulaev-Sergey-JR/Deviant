// Functions of the class library whose body is here instead of in IL.
#pragma once
#include <initializer_list>

#include "runtime.h"

namespace clr {

// It serves only a method that gives as much as the function takes: a class library may have the same
// name with other parameters.
struct Internal { const char* name; void* function; size_t takes; };
template <class Result, class... Taken> Internal internalOf(const char* name, Result (*function)(Taken...)) { return {name, reinterpret_cast<void*>(function), sizeof...(Taken)}; }
#define INTERNAL(name, ...) internalOf(name, +[] __VA_ARGS__)
#define KNOWN(space, name) ([]() -> Class* { static Class* const cls = findKnown(space, name); return cls; }())

// A name is that of the type and the method, with the parameters behind it where there are several.
void addInternals(const Internal* first, size_t count);
void addInternalCall(const char* name, const void* function);   // of the program around us
bool hasInternal(Method* method);
// The class library, whose internal calls are ours to know. All others come from the player.
bool isLibrary(const Image* image);
void* internalFor(Method* method, bool* foreign);               // null when it is not there
std::string parametersOf(const Sig* sig);                       // in the short form: "int,string&"

void addCoreInternals();
void addThreadInternals();
void addMarshalInternals();
void addReflectionInternals();
void addCultureInternals();
void addUnicodeInternals();
void addNetInternals();
void addProcessInternals();
void addFileInternals();
void addSystemInternals();
void addOlderInternals();
void addMono2Internals();                                        // those of the library of old players
void addAlias(const char* name, const char* is);                 // the same function under another name
extern const void* unityTls;                                    // what the player lends to those who speak to servers

// The value a field starts with, as it lies in the file.
const u8* initialData(const Field* field, u32* size = nullptr);

struct GrowingList { void** items; u32 count; };                // a GPtrArray, as the library reads it
GrowingList* newList(const std::vector<void*>& items);

} // namespace clr
