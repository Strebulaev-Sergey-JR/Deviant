#include "helpers.h"

#include <cmath>

#include "locks.h"
#include "store.h"

namespace clr::help {

Object* make(VTable* table) {
    if (!table->cls->isArray() && table->cls->size) return allocate(table, table->cls->size);
    return newObject(table->cls);
}
Array* makeArray(Class* array, i64 length) {
    if (length < 0) clr::raise("OverflowException", "Arithmetic operation resulted in an overflow.");
    return newArrayOf(array, u64(length));
}
Array* makeRanked(Class* array, const i32* numbers, u32 count) {
    const u32 rank = array->rank;
    u32 lengths[32];
    i32 lowers[32] = {};
    if (rank > 32) clr::raise("TypeLoadException");
    const bool both = count == rank * 2;
    for (u32 n = 0; n < rank; n++) {
        const i32 length = numbers[both ? n * 2 + 1 : n];
        if (length < 0) clr::raise("OverflowException", "Arithmetic operation resulted in an overflow.");
        lengths[n] = u32(length);
        if (both) lowers[n] = numbers[n * 2];
    }
    return newArray(array, lengths, lowers);
}
void init(Class* cls) { runStaticInit(cls); }
Object* cast(Object* object, Class* cls) {
    if (!object || clr::isInstance(object, cls)) return object;
    clr::raise("InvalidCastException", "Specified cast is not valid.");
}
Object* isInstance(Object* object, Class* cls) { return clr::isInstance(object, cls); }

void* unbox(Object* object, Class* cls) {
    if (!object) raiseNull();
    // Numbers and the enums made of them lie in memory the same way.
    Class* const own = object->cls();
    if (own == cls || (own->valueType && cls->valueType && (own->enumType || cls->enumType) && own->storage() == cls->storage() && own->storage() != El::Struct && own->storage() != El::Inst)) return object->value();
    clr::raise("InvalidCastException", "Specified cast is not valid.");
}
Object* boxNullable(Class* cls, const void* value) {
    const Field* there = nullptr;
    const Field* held = nullptr;
    for (const Field& field : cls->fields) if (!field.isStatic()) (same(field.name, "value") ? held : there) = &field;
    const u8* const at = static_cast<const u8*>(value);
    return at[there->offset - HEADER] ? box(cls->arguments[0]->cls, at + held->offset - HEADER) : nullptr;
}
void unboxNullable(void* to, Object* object, Class* cls) {
    needLayout(cls);
    memset(to, 0, cls->valueSize());
    if (!object) return;
    Class* const inner = cls->arguments[0]->cls;
    const void* const value = unbox(object, inner);
    u8* const at = static_cast<u8*>(to);
    for (const Field& field : cls->fields) {
        if (field.isStatic()) continue;
        if (same(field.name, "value")) copyValue(at + field.offset - HEADER, value, inner);
        else at[field.offset - HEADER] = 1;
    }
}

void checkElement(Array* array, Object* value) {
    if (!array) raiseNull();
    if (!value) return;
    Class* const element = array->cls()->element;
    if (value->cls() != element && !clr::isInstance(value, element)) clr::raise("ArrayTypeMismatchException", "Attempted to access an element as a type incompatible with the array.");
}
void checkArray(Array* array, Class* element) {
    if (!array) raiseNull();
    if (array->cls()->element != element) clr::raise("ArrayTypeMismatchException", "Attempted to access an element as a type incompatible with the array.");
}

void raise(Object* exception) { clr::raise(exception); }
void raiseAgain(Object* exception) { raiseOn(exception); }
void raiseIndex() { clr::raise("IndexOutOfRangeException", "Index was outside the bounds of the array."); }
void raiseNull() { clr::raise("NullReferenceException", "Object reference not set to an instance of an object"); }
void raiseDivide() { clr::raise("DivideByZeroException", "Attempted to divide by zero."); }
void raiseOverflow() { clr::raise("OverflowException", "Arithmetic operation resulted in an overflow."); }
void raiseMissing(const char* space, const char* name, const char* text) { clr::raise(makeException(space, name, text)); }
void raiseAbsent(const char* name) {
    unserved(name);
    clr::raise("MissingMethodException", name);
}
void raiseRefused(const char* text) {
    unserved(text);
    clr::raise(makeException("System.Runtime.InteropServices", "MarshalDirectiveException", text));
}

void* virtualEntry(Object* object, Method* method) {
    if (!object) raiseNull();
    Method* const target = method->isVirtual() ? virtualTarget(object->cls(), method) : method;
    if (!target) clr::raise("EntryPointNotFoundException", kept(nameOf(method)));
    return unboxingEntryOf(target);
}

void copy(void* to, const void* from, u64 size) {
    if (size && (!to || !from)) raiseNull();
    memmove(to, from, size);
}
void fill(void* to, u32 value, u64 size) {
    if (size && !to) raiseNull();
    memset(to, int(value), size);
}
void shadeCopied(void* to, Class* cls) {
    if (!self()->marking) return;
    if (cls) shadeRange(to, cls, 1);
    else shade(*static_cast<Object**>(to));
}
void copyStruct(void* to, const void* from, Class* cls) {
    if (!to || !from) raiseNull();
    copyValue(to, from, cls);
}

double remainder(double a, double b) { return std::fmod(a, b); }
float remainderF(float a, float b) { return std::fmod(a, b); }
i64 toLong(double value) {
    // The first number above all of them is one that a double holds exactly.
    if (!(value >= -9223372036854775808.0 && value < 9223372036854775808.0)) raiseOverflow();
    return i64(value);
}
u64 toULong(double value) {
    if (!(value > -1.0 && value < 18446744073709551616.0)) raiseOverflow();
    return u64(value);
}
void lock(Object* object) {
    if (!object) clr::raiseNull("obj");
    enter(object, -1);
}
void unlock(Object* object) {
    if (!object) clr::raiseNull("obj");
    if (!leave(object)) clr::raise(makeException("System.Threading", "SynchronizationLockException", "Object synchronization method was called from an unsynchronized block of code."));
}
Object* typeOf(Object* object) {
    if (!object) raiseNull();
    return typeObject(&object->cls()->type);
}
void* perThread(Field* field) { return self()->statics + field->offset; }
Thread* currentThread() { return self(); }

} // namespace clr::help
