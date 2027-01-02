// The class library of .NET 5 and later, System.Private.CoreLib, in the place of Mono's: what is
// different of it. Which of the two it is, is told by the library that is loaded (Known::core).
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "runtime.h"

namespace clr::core {

// Whether a method of the library is ours to do: an internal call, a QCall, or one whose body we
// replace. Asked when its class is read, so that no signature is looked into.
bool owns(Class* cls, const Method* method);
void* find(Method* method);                  // its function, or null

// What the library reads of a type where CoreCLR has its MethodTable. The same for the same type.
u8* methodTable(Type* type);
Type* typeOfTable(const void* table);

// Objects of System.Delegate and System.Threading.Thread get fields of the engine on top.
void addFields(Class* cls, std::vector<Field>& fields);
const char* delegateField(const char* name);  // what Mono's field of a delegate is here

// A program as `dotnet` is given it: the folder its class library lies in, and what its
// runtimeconfig.json tells the library. `root` is where .NET is installed, for programs that bring
// none along. Empty when none is found.
std::string libraryFor(const std::string& program, const std::string& root);
extern std::vector<std::pair<std::string, std::string>> properties;

void started();                              // the library gets its properties and the command line
void ending();                               // those who wait for the end of the process are told
void unhandled(Object* exception);

} // namespace clr::core
