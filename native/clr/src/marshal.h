// Values on their way to code outside of the engine and back, and delegates, which such code may
// call as well.
#pragma once
#include "code.h"

namespace clr {

enum class Way : u8 {
    Same,                 // as it lies in memory
    Flag4, Flag2, Flag1,  // a Boolean in so many bytes; of two bytes, all are set
    Narrow,               // a character as one byte
    Text, Wide, Bstr,     // a String as a copy in UTF-8, in UTF-16, with its length in front
    Builder, WideBuilder, // a buffer that may be written to
    Items,                // an array by its first item
    Struct,               // field by field
    Object,               // an object with fields in order, by its address
    Function,             // a delegate
    Safe, Reference,      // SafeHandle, HandleRef
    Fixed, WideFixed,     // text inside of a struct
    Inline,               // an array inside of a struct
    Custom,               // whatever a marshaler of the program makes of it
    Interface,            // an object of COM by the pointer of one of its interfaces
    Variant,              // anything, as a VARIANT of COM
    Unsupported,
};

// A kind, three words nobody uses, and two addresses' worth of value.
constexpr u32 VARIANT_SIZE = 8 + 2 * sizeof(void*);
struct CustomMarshal;             // which marshaler, and the object once it was asked for
struct NativeType {
    Way way = Way::Same;
    u32 size = sizeof(void*), align = sizeof(void*);
    Class* cls = nullptr;
    u32 count = 0;
    NativeType* item = nullptr;
    CustomMarshal* custom = nullptr;
};
struct NativeField { Field* field; u32 at; NativeType type; };
struct NativeLayout { u32 size = 0, align = 1; bool same = true; std::vector<NativeField> fields; };

NativeType nativeOf(Image* image, Type* type, Blob spec, bool wide, bool inside);
const NativeLayout* nativeLayoutOf(Class* cls);
// The managed value is told by its place, the other one by where it lies or is to lie.
void toNative(const NativeType& type, void* to, const void* from);
void toManaged(const NativeType& type, void* to, const void* from);
void releaseNative(const NativeType& type, void* native);

// How one argument travels.
struct Passing {
    NativeType type;
    bool byref = false, in = true, out = false;
    bool address = false;                 // a value that goes by the address of a copy (LPStruct)
    bool sized = false;                   // an array that comes back, as long as is said:
    i32 sizeParam = -1, sizeConst = 0;    // the value of that argument, and so many more
};
struct Outside {
    std::vector<Passing> arguments;
    Passing result;
    bool wide = false, keepsError = false, plainResult = true;
};
const Outside* outsideOf(Method* method);
const Outside* outsideOf(Image* image, const Sig* sig);   // a function of the system, by its address

// ---- Delegates

Object* newDelegate(Class* cls, Object* target, Method* method);
void setDelegate(Object* delegate, Object* target, Method* method, void* entry = nullptr);
void makeMulticast(Object* delegate);
void* multicastEntry(Class* delegate);   // what calls all of a list, for a delegate of that class
Method* methodOf(Object* delegate);
Object* delegateFor(void* function, Class* cls);
void* functionFor(Object* delegate);
Method* invokeOf(Class* delegate);
Method* methodAt(void* entry);           // whose entry an address is
Object* runAsync(Object* result);        // what BeginInvoke has put off
void queueAside(Object* result);       // has it run on a thread of the pool, for the old library

extern void* (*findPlugin)(const char* name);  // where the player keeps its libraries
void* addLibraries(void* load, void* symbol, void* close, void* data);  // functions that are asked last
void removeLibraries(void* all);
void renameLibrary(const char* from, const char* to);
void* resolveNative(Method* method);           // throws when it is not there

} // namespace clr
