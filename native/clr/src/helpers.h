// What compiled code calls when something takes more than a few instructions.
#pragma once
#include "runtime.h"

namespace clr::help {

Object* make(VTable* table);
Array* makeArray(Class* array, i64 length);
Array* makeRanked(Class* array, const i32* numbers, u32 count);
void init(Class* cls);
Object* cast(Object* object, Class* cls);
Object* isInstance(Object* object, Class* cls);
void* unbox(Object* object, Class* cls);
Object* boxNullable(Class* cls, const void* value);
void unboxNullable(void* to, Object* object, Class* cls);
void checkElement(Array* array, Object* value);
void checkArray(Array* array, Class* element);
void raise(Object* exception);
void raiseAgain(Object* exception);
void raiseIndex();
void raiseNull();
void raiseDivide();
void raiseOverflow();
void raiseMissing(const char* space, const char* name, const char* text);
void raiseAbsent(const char* name);                     // a function of the engine that is not there
void raiseRefused(const char* text);                    // a value native code would want in a form we do not know
void* virtualEntry(Object* object, Method* method);
Object* makeDelegate(Class* cls, Object* target, Method* method);
Object* makeDelegateFrom(Class* cls, Object* target, void* entry);
Array* delegateChain(Object* delegate);   // of a multicast delegate of the old library, the first first
void bindDelegate(Object* delegate, Object* target, void* entry);
void copy(void* to, const void* from, u64 size);
void fill(void* to, u32 value, u64 size);
void shadeCopied(void* to, Class* cls);
void copyStruct(void* to, const void* from, Class* cls);
double remainder(double a, double b);
float remainderF(float a, float b);
i64 toLong(double value);          // with a check, for conv.ovf
u64 toULong(double value);
void lock(Object* object);
void unlock(Object* object);
Object* typeOf(Object* object);
void* perThread(Field* field);
Thread* currentThread();           // for compiled code that keeps no register for it (x86)

} // namespace clr::help
