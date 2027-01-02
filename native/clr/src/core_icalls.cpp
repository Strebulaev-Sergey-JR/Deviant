// What the library of .NET 5 and later asks of the engine: internal calls, which are found by the
// name of the type and the method and the number of parameters, and QCalls, which are found by the
// name the library imports them by. A struct of one word comes as that word; those the library
// makes to hand a place of the caller's are the ones below.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <unordered_map>

#include "code.h"
#include "core.h"
#include "helpers.h"
#include "icalls.h"
#include "locks.h"
#include "marshal.h"
#include "program.h"
#include "reflection.h"
#include "threads.h"

namespace clr::core {

namespace {

// QCallTypeHandle, and QCallAssembly alike: the place of the object and what it names.
struct OfType { Object** at; void* table; };
struct Back { Object** at; };               // ObjectHandleOnStack, StringHandleOnStack
struct OfObject { Object* object; };         // RuntimeTypeHandle
struct OfThread { void* handle; };

struct Entry { const char* name; void* function; };
#define FUNCTION(name, ...) {name, reinterpret_cast<void*>(+ __VA_ARGS__)}

void give(Back place, const void* object) { store(place.at, static_cast<Object*>(const_cast<void*>(object))); }

Type* typeAt(const void* table) {
    Type* const type = typeOfTable(table);
    if (!type) raiseNull();
    return type;
}
Class* classAt(const void* table) {
    Class* const cls = typeAt(table)->cls;
    if (!cls->open && !needLayout(cls)) raiseMissing();
    return cls;
}
Type* typeIn(Object* object) {
    if (!object) raiseNull();
    return typeFrom(object);
}
Object* typeOr(Class* cls) { return cls ? typeObject(&cls->type) : nullptr; }

Field* threadField(const char* name) { return fieldOf(known.thread, name); }

// ---- Waiting

i32 waitFor(const sys::Handle* handles, i32 count, bool all, i32 milliseconds) {
    checkEnding();
    const u64 begun = sys::ticks();
    for (i32 left = milliseconds;;) {
        Object* const own = internalOf(self());
        changeState(own, WAITING, 0);
        const u32 result = sys::wait(handles, count, all, left);
        changeState(own, 0, WAITING);
        if (result != sys::WAIT_ALERTED) return i32(result);
        checkInterrupted(self());
        if (milliseconds >= 0) left = i32(std::max<i64>(0, milliseconds - i64(sys::ticks() - begun) / 10000));
    }
}

void lockNow(Object* object, i32 milliseconds, u8* taken) {
    if (!object) raiseNull("obj");
    if (taken && *taken) raise("ArgumentException", "Argument must be initialized to false");
    const bool got = enter(object, milliseconds);
    if (taken) *taken = got;
}
[[noreturn]] void notOwner() { raise(makeException("System.Threading", "SynchronizationLockException", "Object synchronization method was called from an unsynchronized block of code.")); }

// ---- Handles. The library reads the object straight from a handle, so a handle is a place.

std::mutex placesLock;
std::unordered_map<void*, u32> places;
struct Dependent { u32 primary, secondary; };
std::unordered_map<void*, Dependent> dependents;

void* newPlace(Object* object, Hold hold) {
    const u32 handle = newHandle(object, hold);
    void* const at = handleAddress(handle);
    const std::lock_guard guard(placesLock);
    places[at] = handle;
    return at;
}
u32 handleOf(void* at) {
    const std::lock_guard guard(placesLock);
    const auto found = places.find(at);
    return found == places.end() ? 0 : found->second;
}
void freePlace(void* at) {
    u32 handle;
    {
        const std::lock_guard guard(placesLock);
        const auto found = places.find(at);
        if (found == places.end()) return;
        handle = found->second;
        places.erase(found);
    }
    freeHandle(handle);
}
Dependent dependentOf(void* at) {
    const std::lock_guard guard(placesLock);
    const auto found = dependents.find(at);
    return found == dependents.end() ? Dependent{0, 0} : found->second;
}

// ---- Values

i32 hashOf(Object* object) { return object ? i32(u32(u64(uintptr_t(object) >> 4) * 2654435761u) >> 2) : 0; }

// Object.Equals or GetHashCode of one of them, as its class has it.
Object* ask(const char* name, int count, Object* of, Object* other) {
    Method* const method = virtualTarget(of->cls(), findMethod(known.object, name, count));
    void* arguments[] = {other};
    return invoke(method, method->cls->valueType ? of->value() : static_cast<void*>(of), count ? arguments : nullptr, nullptr);
}

bool equalValues(Object* a, Object* b) {
    if (!b || a->cls() != b->cls()) return false;
    for (const Field& field : a->cls()->fields) {
        if (field.isStatic()) continue;
        const u8 *const x = reinterpret_cast<u8*>(a) + field.offset, *const y = reinterpret_cast<u8*>(b) + field.offset;
        if (isReference(field.type)) {
            Object *const p = *reinterpret_cast<Object* const*>(x), *const q = *reinterpret_cast<Object* const*>(y);
            if (p == q) continue;
            if (!p || !q || !*static_cast<u8*>(ask("Equals", 1, p, q)->value())) return false;
            continue;
        }
        const El el = field.type->cls->storage();
        if (el == El::Struct || el == El::Inst) {
            if (!*static_cast<u8*>(ask("Equals", 1, box(field.type->cls, x), box(field.type->cls, y))->value())) return false;
        } else if (el == El::R4) {
            const float p = *reinterpret_cast<const float*>(x), q = *reinterpret_cast<const float*>(y);
            if (p != q && !(std::isnan(p) && std::isnan(q))) return false;
        } else if (el == El::R8) {
            const double p = *reinterpret_cast<const double*>(x), q = *reinterpret_cast<const double*>(y);
            if (p != q && !(std::isnan(p) && std::isnan(q))) return false;
        } else if (memcmp(x, y, sizeOf(field.type))) return false;
    }
    return true;
}

i32 hashValues(Object* object) {
    u64 hash = mix(object->cls(), 5);
    for (const Field& field : object->cls()->fields) {
        if (field.isStatic()) continue;
        u8* const at = reinterpret_cast<u8*>(object) + field.offset;
        Object* one = nullptr;
        const El el = isReference(field.type) ? El::Class : field.type->cls->storage();
        if (isReference(field.type)) one = *reinterpret_cast<Object**>(at);
        else if (el == El::Struct || el == El::Inst) one = box(field.type->cls, at);
        else { hash = mix(hash, hashBytes(at, sizeOf(field.type))); continue; }
        if (one) hash = mix(hash, u64(u32(*static_cast<i32*>(ask("GetHashCode", 0, one, nullptr)->value()))));
    }
    return i32(u32(hash >> 16));
}

// ---- Arrays

u32 rankOf(const Array* array) { return array->cls()->type.el == El::SzArray ? 1 : array->cls()->rank; }

void storeItem(Array* array, Object* value, u64 at) {
    if (at >= array->length) raise("IndexOutOfRangeException", "Index was outside the bounds of the array.");
    Class* const element = array->cls()->element;
    u8* const to = array->data + at * array->cls()->elementSize;
    const char* const unfit = "Object cannot be stored in an array of this type.";
    if (!element->valueType) {
        if (value && !isInstance(value, element)) raise("InvalidCastException", unfit);
        return store(reinterpret_cast<Object**>(to), value);
    }
    if (element->nullable) return help::unboxNullable(to, value, element);
    if (!value) { memset(to, 0, element->valueSize()); return; }
    Class* const own = value->cls();
    if (own != element && !(own->valueType && own->storage() == element->storage() && own->storage() != El::Struct)) raise("InvalidCastException", unfit);
    copyValue(to, value->value(), element);
}

void copyItems(Array* from, i32 start, Array* to, i32 at, i32 count) {
    if (!from) raiseNull("sourceArray");
    if (!to) raiseNull("destinationArray");
    if (rankOf(from) != rankOf(to)) raise("RankException", "The specified arrays must have the same number of dimensions.");
    if (from->bounds) start -= from->bounds[0].lower;
    if (to->bounds) at -= to->bounds[0].lower;
    if (count < 0 || start < 0 || at < 0) raise("ArgumentOutOfRangeException", "Non-negative number required.");
    if (u64(start) + u64(count) > from->length || u64(at) + u64(count) > to->length) raise("ArgumentException", "Source array was not long enough.");
    Class *const x = from->cls()->element, *const y = to->cls()->element;
    const size_t size = to->cls()->elementSize;
    if (x == y || (!x->valueType && !y->valueType && assignable(x, y)) ||
        (x->valueType && y->valueType && x->valueSize() == y->valueSize() && !x->hasPointers && !y->hasPointers && (x->enumType || y->enumType || x->storage() == y->storage()))) {
        memmove(to->data + size_t(at) * size, from->data + size_t(start) * size, size_t(count) * size);
        if (!y->valueType || y->hasPointers) shadeRange(to->data + size_t(at) * size, y, u64(count));
        return;
    }
    // One at a time: boxing, unboxing, or a cast that each has to stand.
    const bool backwards = from == to && at > start;
    for (i32 n = 0; n < count; n++) {
        const i32 one = backwards ? count - 1 - n : n;
        Object* const value = x->valueType ? box(x, from->data + size_t(start + one) * from->cls()->elementSize) : from->items<Object*>()[start + one];
        storeItem(to, value, u64(at + one));
    }
}

void clearItems(Array* array, u64 from, u64 count) {
    if (from + count > array->length) raise("IndexOutOfRangeException", "Index was outside the bounds of the array.");
    const size_t size = array->cls()->elementSize;
    memset(array->data + from * size, 0, count * size);
}

u32 dimensionOf(Array* array, i32 dimension) {
    if (dimension < 0 || u32(dimension) >= rankOf(array)) raise("IndexOutOfRangeException", "Index was outside the bounds of the array.");
    return u32(dimension);
}
i32 lengthOf(Array* array, i32 dimension) { const u32 n = dimensionOf(array, dimension); return array->bounds ? i32(array->bounds[n].length) : i32(array->length); }
i32 lowerOf(Array* array, i32 dimension) { const u32 n = dimensionOf(array, dimension); return array->bounds ? array->bounds[n].lower : 0; }

void moveReferences(void* to, const void* from, uptr size) {
    if (!size) return;
    if (!to || !from) raiseNull();
    memmove(to, from, size);
    // The collector hears of whatever may be a reference among what was moved.
    if (!self()->marking) return;
    for (uptr n = 0; n + sizeof(void*) <= size; n += sizeof(void*)) {
        const void* const word = *reinterpret_cast<void* const*>(static_cast<u8*>(to) + n);
        if (Object* const object = objectAt(word)) shade(object);
    }
}

// ---- Enums

i64 numberAt(El el, const void* at) {
    switch (el) {
        case El::I1: return *static_cast<const i8*>(at);
        case El::U1: case El::Bool: return *static_cast<const u8*>(at);
        case El::I2: return *static_cast<const i16*>(at);
        case El::U2: case El::Char: return *static_cast<const u16*>(at);
        case El::I4: return *static_cast<const i32*>(at);
        case El::U4: return *static_cast<const u32*>(at);
        default: return *static_cast<const i64*>(at);
    }
}

// The values of an enum as the numbers without a sign that the library sorts them as, and their names.
void enumNames(OfType type, Back values, Back names, i32 wanted) {
    Class* const cls = classAt(type.table);
    if (!cls->enumType || !needFields(cls)) raise("ArgumentException", "Type provided must be an Enum.");
    Class* element = cls->element;
    const u32 size = element->valueSize();
    const El storage = element->storage();
    if (storage != El::Char && storage != El::Bool) element = size == 1 ? known.u1 : size == 2 ? known.u2 : size == 4 ? known.u4 : known.u8;
    const u64 mask = size >= 8 ? ~0ull : (1ull << size * 8) - 1;
    std::vector<std::pair<u64, const Field*>> all;
    for (const Field& field : cls->fields) {
        if (!field.isStatic() || !field.isLiteral()) continue;
        Object* const value = constantOf(cls->image, field.token, field.type);
        all.push_back({value ? u64(numberAt(storage, value->value())) & mask : 0, &field});
    }
    std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    Array* const numbers = newArray(element, all.size());
    give(values, numbers);
    for (size_t n = 0; n < all.size(); n++) memcpy(numbers->data + n * size, &all[n].first, size);
    if (!wanted) return;
    Array* const texts = newArray(known.string, all.size());
    give(names, texts);
    for (size_t n = 0; n < all.size(); n++) store(&texts->items<Object*>()[n], static_cast<Object*>(newString(all[n].second->name)));
}

Object* boxNumber(Object* type, i64 value) {
    Class* const cls = typeIn(type)->cls;
    if (!needLayout(cls)) raiseMissing();
    return box(cls, &value);
}

// ---- Types

i32 elementTypeOf(const Type* type) {
    if (type->byref) return 0x10;
    const Class* const cls = type->cls;
    switch (type->el) {
        case El::Object: case El::String: case El::Class: return 0x12;
        case El::Struct: return 0x11;
        case El::Inst: return cls->valueType ? 0x11 : 0x12;
        default: return i32(type->el);
    }
}

// TypeNameFormatFlags: 1 with the namespace, 2 with what its arguments are, 4 with the assembly.
void constructName(OfType type, i32 flags, Back to) {
    Type* const of = typeAt(type.table);
    std::string name;
    if (!flags) {
        name = typeName(of, Naming::Plain);
        const size_t stop = name.find('[');
        const size_t dot = name.find_last_of(".+", stop);
        if (dot != std::string::npos) name.erase(0, dot + 1);
        if (const size_t open = name.find('['); open != std::string::npos && !of->cls->isArray()) name.resize(open);
    } else {
        name = typeName(of, (flags & 4) ? Naming::Qualified : (flags & 2) ? Naming::Full : Naming::Plain);
    }
    give(to, newString(name));
}

std::vector<Type*> typesAt(void* const* tables, i32 count) {
    std::vector<Type*> all;
    for (i32 n = 0; n < count; n++) all.push_back(typeAt(tables[n]));
    return all;
}

Class* withArguments(OfType type, void* const* tables, i32 count) {
    Class* const cls = typeAt(type.table)->cls;
    Class* const definition = cls->definition ? cls->definition : cls;
    if (u32(count) != definition->arguments.count) raise("ArgumentException", "The number of generic arguments does not fit the type.");
    Class* const made = instantiate(definition, typesAt(tables, count));
    if (!made) raiseMissing();
    return made;
}

Object* construct(Class* cls) {
    if (!needLayout(cls) || !needTable(cls)) raiseMissing();
    Object* const object = newObject(cls);
    if (Method* const ctor = constructorOf(cls, {})) invoke(ctor, cls->valueType ? object->value() : static_cast<void*>(object), nullptr, nullptr);
    return object;
}

// ---- Threads

void* handleFor(Object* managed) { return get<void*>(managed, CLR_FIELD(known.thread, "_DONT_USE_InternalThread")); }
Object* threadBehind(OfThread thread) {
    Object* const managed = *static_cast<Object**>(thread.handle);
    if (!managed) raiseNull();
    return managed;
}

void startThreadNative(OfThread thread, i32 stackSize, i32 priority, const char16*) {
    Object* const managed = threadBehind(thread);
    managed->at<i32>(threadField("stack_size")->offset) = stackSize;
    managed->at<i32>(threadField("priority")->offset) = priority;
    if (!startThread(managed, nullptr)) raise("OutOfMemoryException");
}

// ---- The tables

const Entry internals[] = {
    FUNCTION("System.Object::MemberwiseClone/0", [](Object* object) -> Object* { return clone(object); }),
    FUNCTION("System.Object::GetType/0", [](Object* object) -> Object* { return help::typeOf(object); }),

    // Text
    FUNCTION("System.String::FastAllocateString/1", [](i32 length) -> Object* { return newString(length); }),
    FUNCTION("System.String::Intern/0", [](String* text) -> Object* { return intern(text, true); }),
    FUNCTION("System.String::IsInterned/0", [](String* text) -> Object* { return intern(text, false); }),
    FUNCTION("System.String::SetTrailByte/1", [](String*, u8) -> void {}),
    FUNCTION("System.String::TryGetTrailByte/1", [](String*, u8* out) -> bool { *out = 0; return false; }),

    // RuntimeHelpers
    FUNCTION("System.Runtime.CompilerServices.RuntimeHelpers::InitializeArray/2", [](Array* array, const Field* field) -> void {
        if (!array || !field) raiseNull();
        u32 size = 0;
        const u8* const data = initialData(field, &size);
        if (!data || size > array->length * array->cls()->elementSize) raise("ArgumentException", "Field handle is not valid.");
        memcpy(array->data, data, size);
    }),
    FUNCTION("System.Runtime.CompilerServices.RuntimeHelpers::GetSpanDataFrom/3", [](const Field* field, OfObject target, i32* count) -> const void* {
        u32 size = 0;
        const u8* const data = field ? initialData(field, &size) : nullptr;
        if (!data) raise("ArgumentException", "Field handle is not valid.");
        u32 align = 1;
        *count = i32(size / sizeOf(typeIn(target.object), &align));
        return data;
    }),
    FUNCTION("System.Runtime.CompilerServices.RuntimeHelpers::GetObjectValue/1", [](Object* object) -> Object* { return object && object->cls()->valueType ? clone(object) : object; }),
    FUNCTION("System.Runtime.CompilerServices.RuntimeHelpers::GetHashCode/1", [](Object* object) -> i32 { return hashOf(object); }),
    FUNCTION("System.Runtime.CompilerServices.RuntimeHelpers::TryGetHashCode/1", [](Object* object) -> i32 { return hashOf(object); }),
    FUNCTION("System.Runtime.CompilerServices.RuntimeHelpers::Equals/2", [](Object* a, Object* b) -> bool {
        if (a == b) return true;
        if (!a || !b || a->cls() != b->cls() || !a->cls()->valueType) return false;
        return !memcmp(a->value(), b->value(), a->cls()->valueSize());
    }),
    FUNCTION("System.Runtime.CompilerServices.RuntimeHelpers::EnsureSufficientExecutionStack/0", []() -> void {}),
    FUNCTION("System.Runtime.CompilerServices.RuntimeHelpers::TryEnsureSufficientExecutionStack/0", []() -> bool { return true; }),
    FUNCTION("System.Runtime.CompilerServices.RuntimeHelpers::PrepareDelegate/1", [](Object*) -> void {}),
    FUNCTION("System.Runtime.CompilerServices.RuntimeHelpers::AllocateUninitializedClone/1", [](Object* object) -> Object* { return clone(object); }),
    FUNCTION("System.Runtime.CompilerServices.RuntimeHelpers::Box/2", [](const void* table, const void* value) -> Object* { return box(classAt(table), value); }),
    FUNCTION("System.Runtime.CompilerServices.MethodTable::GetNumInstanceFieldBytes/0", [](const void* table) -> u32 { Class* const cls = classAt(table); return cls->size - HEADER; }),

    // ValueType and Enum
    FUNCTION("System.ValueType::Equals/1", [](Object* self_, Object* other) -> bool { return equalValues(self_, other); }),
    FUNCTION("System.ValueType::GetHashCode/0", [](Object* self_) -> i32 { return hashValues(self_); }),
    FUNCTION("System.Enum::InternalBoxEnum/2", [](Object* type, i64 value) -> Object* { return boxNumber(type, value); }),
    FUNCTION("System.Enum::InternalGetCorElementType/1", [](const void* table) -> i32 {
        Class* const cls = classAt(table);
        return i32(cls->enumType ? enumBase(cls)->type.el : cls->type.el);
    }),
    FUNCTION("System.RuntimeType::_CreateEnum/2", [](Object* type, i64 value) -> Object* { return boxNumber(type, value); }),
    FUNCTION("System.RuntimeType::AllocateValueType/2", [](Object* type, Object* value) -> Object* {
        Object* const made = newObject(typeIn(type)->cls);
        if (value) copyValue(made->value(), value->value(), made->cls());
        return made;
    }),
    FUNCTION("System.RuntimeType::CanValueSpecialCast/2", [](Object*, Object*) -> bool { return false; }),
    FUNCTION("System.Type::GetTypeFromHandleUnsafe/1", [](const void* table) -> Object* { Type* const type = typeOfTable(table); return type ? typeObject(type) : nullptr; }),

    // RuntimeTypeHandle
    FUNCTION("System.RuntimeTypeHandle::IsInstanceOfType/2", [](Object* type, Object* object) -> bool { return object && isInstance(object, typeIn(type)->cls) != nullptr; }),
    FUNCTION("System.RuntimeTypeHandle::GetCorElementType/1", [](Object* type) -> i32 { return elementTypeOf(typeIn(type)); }),
    FUNCTION("System.RuntimeTypeHandle::GetBaseType/1", [](Object* type) -> Object* {
        const Type* const of = typeIn(type);
        return of->byref || of->cls->isInterface() || of->el == El::Ptr ? nullptr : typeOr(of->cls->parent);
    }),
    FUNCTION("System.RuntimeTypeHandle::GetElementType/1", [](Object* type) -> Object* {
        const Type* const of = typeIn(type);
        if (of->byref) return typeObject(&of->cls->type);
        return of->cls->isArray() || of->el == El::Ptr ? typeOr(of->cls->element) : nullptr;
    }),
    FUNCTION("System.RuntimeTypeHandle::GetAttributes/1", [](Object* type) -> i32 { return i32(typeIn(type)->cls->flags); }),
    FUNCTION("System.RuntimeTypeHandle::GetDeclaringType/1", [](Object* type) -> Object* { return typeOr(typeIn(type)->cls->outer); }),
    FUNCTION("System.RuntimeTypeHandle::GetArrayRank/1", [](Object* type) -> i32 { const Class* const cls = typeIn(type)->cls; return cls->type.el == El::SzArray ? 1 : cls->rank; }),
    FUNCTION("System.RuntimeTypeHandle::GetToken/1", [](Object* type) -> i32 { return i32(typeIn(type)->cls->token); }),
    FUNCTION("System.RuntimeTypeHandle::IsInterface/1", [](Object* type) -> bool { const Type* const of = typeIn(type); return !of->byref && of->cls->isInterface(); }),
    FUNCTION("System.RuntimeTypeHandle::IsValueType/1", [](Object* type) -> bool { const Type* const of = typeIn(type); return !of->byref && of->cls->valueType; }),
    FUNCTION("System.RuntimeTypeHandle::IsByRefLike/1", [](Object* type) -> bool {
        const Class* const cls = typeIn(type)->cls;
        return cls->token && hasAttribute(cls->image, cls->token, "System.Runtime.CompilerServices", "IsByRefLikeAttribute");
    }),
    FUNCTION("System.RuntimeTypeHandle::IsGenericVariable/1", [](Object* type) -> bool { const El el = typeIn(type)->el; return el == El::Var || el == El::MVar; }),
    FUNCTION("System.RuntimeTypeHandle::ContainsGenericVariables/1", [](Object* type) -> bool { return typeIn(type)->cls->open; }),
    FUNCTION("System.RuntimeTypeHandle::CanCastTo/2", [](Object* from, Object* to) -> bool { return assignable(typeIn(from)->cls, typeIn(to)->cls); }),
    FUNCTION("System.RuntimeTypeHandle::CompareCanonicalHandles/2", [](Object* a, Object* b) -> bool { return a == b; }),
    FUNCTION("System.RuntimeTypeHandle::IsEquivalentTo/2", [](Object* a, Object* b) -> bool { return a == b; }),
    FUNCTION("System.RuntimeTypeHandle::IsUnmanagedFunctionPointer/1", [](Object*) -> bool { return false; }),
    FUNCTION("System.RuntimeTypeHandle::GetInterfaces/1", [](Object* type) -> Object* {
        Class* const cls = typeIn(type)->cls;
        if (!needTable(cls)) raiseMissing();
        Array* const all = newArray(findKnown("System", "Type"), cls->interfaces.count);
        for (u32 n = 0; n < cls->interfaces.count; n++) store(&all->items<Object*>()[n], typeObject(&cls->interfaces[n]->type));
        return all;
    }),

    // Arrays
    FUNCTION("System.Array::InternalCreate/4", [](Object* element, i32 rank, const i32* lengths, const i32* lowers) -> Object* {
        Class* const of = typeIn(element)->cls;
        bool plain = rank == 1 && (!lowers || !lowers[0]);
        Class* const cls = plain ? arrayOf(of) : arrayOf(of, u32(rank));
        u32 sizes[32] = {};
        if (rank < 1 || rank > 32) raise("ArgumentException", "Only arrays of 1 to 32 dimensions.");
        for (i32 n = 0; n < rank; n++) {
            if (lengths[n] < 0) raise("ArgumentOutOfRangeException", "Non-negative number required.");
            sizes[n] = u32(lengths[n]);
        }
        return newArray(cls, sizes, lowers);
    }),
    FUNCTION("System.Array::Copy/5", [](Array* from, i32 start, Array* to, i32 at, i32 count) -> void { copyItems(from, start, to, at, count); }),
    FUNCTION("System.Array::ConstrainedCopy/5", [](Array* from, i32 start, Array* to, i32 at, i32 count) -> void { copyItems(from, start, to, at, count); }),
    FUNCTION("System.Array::Copy/3", [](Array* from, Array* to, i32 count) -> void {
        copyItems(from, from && from->bounds ? from->bounds[0].lower : 0, to, to && to->bounds ? to->bounds[0].lower : 0, count);
    }),
    FUNCTION("System.Array::Clear/1", [](Array* array) -> void { if (!array) raiseNull("array"); clearItems(array, 0, array->length); }),
    FUNCTION("System.Array::Clear/3", [](Array* array, i32 from, i32 count) -> void {
        if (!array) raiseNull("array");
        const i32 lower = array->bounds ? array->bounds[0].lower : 0;
        if (from < lower || count < 0) raise("IndexOutOfRangeException", "Index was outside the bounds of the array.");
        clearItems(array, u64(from - lower), u64(count));
    }),
    FUNCTION("System.Array::GetLength/1", [](Array* array, i32 dimension) -> i32 { return lengthOf(array, dimension); }),
    FUNCTION("System.Array::GetLowerBound/1", [](Array* array, i32 dimension) -> i32 { return lowerOf(array, dimension); }),
    FUNCTION("System.Array::GetUpperBound/1", [](Array* array, i32 dimension) -> i32 { return lowerOf(array, dimension) + lengthOf(array, dimension) - 1; }),
    FUNCTION("System.Array::InternalGetValue/1", [](Array* array, uptr at) -> Object* {
        if (at >= array->length) raise("IndexOutOfRangeException", "Index was outside the bounds of the array.");
        Class* const element = array->cls()->element;
        const u8* const from = array->data + at * array->cls()->elementSize;
        return element->valueType ? box(element, from) : *reinterpret_cast<Object* const*>(from);
    }),
    FUNCTION("System.Array::InternalSetValue/2", [](Array* array, Object* value, uptr at) -> void { storeItem(array, value, at); }),

    FUNCTION("System.Buffer::__BulkMoveWithWriteBarrier/3", [](void* to, const void* from, uptr size) -> void { moveReferences(to, from, size); }),

    // Delegates
    FUNCTION("System.Delegate::InternalAlloc/1", [](Object* type) -> Object* { return newObject(typeIn(type)->cls); }),
    FUNCTION("System.Delegate::InternalAllocLike/1", [](Object* like) -> Object* { return newObject(like->cls()); }),
    FUNCTION("System.Delegate::GetMulticastInvoke/0", [](Object* delegate) -> void* { return multicastEntry(delegate->cls()); }),
    FUNCTION("System.Delegate::GetInvokeMethod/0", [](Object*) -> void* { return nullptr; }),
    FUNCTION("System.Delegate::InternalEqualMethodHandles/2", [](Object* a, Object* b) -> bool { return methodOf(a) == methodOf(b); }),
    FUNCTION("System.Delegate::GetTarget/0", [](Object* delegate) -> Object* { return get<Object*>(delegate, CLR_FIELD(known.delegate, "m_target")); }),

    // The environment
    FUNCTION("System.Environment::get_CurrentManagedThreadId/0", []() -> i32 { return get<i32>(currentThread(), threadField("managed_id")); }),
    FUNCTION("System.Environment::get_ExitCode/0", []() -> i32 { return exitCode; }),
    FUNCTION("System.Environment::set_ExitCode/1", [](i32 code) -> void { exitCode = code; }),
    FUNCTION("System.Environment::get_TickCount/0", []() -> i32 { return i32(sys::ticks() / 10000); }),
    FUNCTION("System.Environment::get_TickCount64/0", []() -> i64 { return i64(sys::ticks() / 10000); }),
    FUNCTION("System.Environment::FailFast/1", [](String* message) -> void { fatal("the program gave up: %s", text(message).c_str()); }),
    FUNCTION("System.Environment::FailFast/2", [](String* message, Object*) -> void { fatal("the program gave up: %s", text(message).c_str()); }),
    FUNCTION("System.Environment::FailFast/3", [](String* message, Object*, String*) -> void { fatal("the program gave up: %s", text(message).c_str()); }),
    FUNCTION("System.Diagnostics.Debugger::get_IsAttached/0", []() -> bool { return false; }),
    FUNCTION("System.Diagnostics.Debugger::IsLogging/0", []() -> bool { return false; }),
    FUNCTION("System.IO.Stream::HasOverriddenBeginEndRead/0", [](Object*) -> bool { return false; }),
    FUNCTION("System.IO.Stream::HasOverriddenBeginEndWrite/0", [](Object*) -> bool { return false; }),
    FUNCTION("System.Threading.ThreadPool::GetNextConfigUInt32Value/4", [](i32, u32* value, u8* isBoolean, void** name) -> i32 {
        *value = 0;
        *isBoolean = 0;
        *name = nullptr;
        return -1;
    }),
    FUNCTION("System.Array::GetCorElementTypeOfElementType/0", [](Array* array) -> i32 {
        Class* const element = array->cls()->element;
        return element->enumType ? i32(enumBase(element)->type.el) : elementTypeOf(&element->type);
    }),
    FUNCTION("System.GC::GetMemoryInfo/2", [](Object*, i32) -> void {}),

    // Exceptions
    FUNCTION("System.Exception::GetStackTrace/0", [](Object* exception) -> Object* {
        const Array* const trace = static_cast<Array*>(get<Object*>(exception, CLR_FIELD(known.exception, "_stackTrace")));
        std::string all;
        for (u64 n = 0; trace && n + 1 < trace->length; n += 2) {
            const Method* const method = reinterpret_cast<Method*>(uintptr_t(reinterpret_cast<const u64*>(trace->data)[n]));
            std::string name = nameOf(method);
            std::replace(name.begin(), name.end(), ':', '.');
            if (!all.empty()) all += sys::WINDOWS ? "\r\n" : "\n";
            all += "   at " + name + "()";
        }
        return newString(all);
    }),
    FUNCTION("System.Exception::IsImmutableAgileException/1", [](Object*) -> bool { return false; }),
    FUNCTION("System.Exception::PrepareForForeignExceptionRaise/0", []() -> void {}),
    FUNCTION("System.Exception::GetExceptionCount/0", []() -> u32 { return 0; }),
    FUNCTION("System.Exception::GetStackTracesDeepCopy/3", [](Object* exception, Object** trace, Object** dynamic) -> void {
        store(trace, get<Object*>(exception, CLR_FIELD(known.exception, "_stackTrace")));
        store(dynamic, static_cast<Object*>(nullptr));
    }),
    FUNCTION("System.Exception::SaveStackTracesFromDeepCopy/3", [](Object* exception, Object* trace, Object*) -> void {
        store(&exception->at<Object*>(CLR_FIELD(known.exception, "_stackTrace")->offset), trace);
    }),

    // The collector
    FUNCTION("System.GC::_SuppressFinalize/1", [](Object* object) -> void { if (!object) raiseNull("obj"); if (object->cls()->hasFinalizer) wantFinalizer(object, false); }),
    FUNCTION("System.GC::_ReRegisterForFinalize/1", [](Object* object) -> void { if (!object) raiseNull("obj"); if (object->cls()->hasFinalizer) wantFinalizer(object, true); }),
    FUNCTION("System.GC::GetMaxGeneration/0", []() -> i32 { return 2; }),
    FUNCTION("System.GC::GetGeneration(object)", [](Object*) -> i32 { return 0; }),
    FUNCTION("System.GC::GetGenerationWR/1", [](void*) -> i32 { return 0; }),
    FUNCTION("System.GC::_CollectionCount/2", [](i32, i32) -> i32 { return collections(); }),
    FUNCTION("System.GC::GetAllocatedBytesForCurrentThread/0", []() -> i64 { return i64(self()->allocated); }),
    FUNCTION("System.GC::GetTotalAllocatedBytes/1", [](u8) -> i64 { return i64(usedBytes()); }),
    FUNCTION("System.GC::GetSegmentSize/0", []() -> u64 { return 16ull << 20; }),
    FUNCTION("System.GC::GetGenerationSize/1", [](i32) -> u64 { return usedBytes(); }),
    FUNCTION("System.GC::GetLastGCPercentTimeInGC/0", []() -> i32 { return 0; }),
    FUNCTION("System.GC::_GetTotalPauseDuration/0", []() -> i64 { return 0; }),
    FUNCTION("System.GC::AllocateNewArray/3", [](const void* table, i32 length, i32) -> Object* { return newArrayOf(classAt(table), u64(length)); }),

    // GCHandle and DependentHandle: GCHandleType is numbered as ours are.
    FUNCTION("System.Runtime.InteropServices.GCHandle::InternalAlloc/2", [](Object* value, i32 type) -> void* { return newPlace(value, Hold(type)); }),
    FUNCTION("System.Runtime.InteropServices.GCHandle::InternalFree/1", [](void* at) -> void { freePlace(at); }),
    FUNCTION("System.Runtime.InteropServices.GCHandle::InternalSet/2", [](void* at, Object* value) -> void { setHandleTarget(handleOf(at), value); }),
    FUNCTION("System.Runtime.InteropServices.GCHandle::InternalCompareExchange/3", [](void* at, Object* value, Object* old) -> Object* {
        const std::atomic_ref<Object*> place(*static_cast<Object**>(at));
        Object* seen = old;
        if (place.compare_exchange_strong(seen, value) && value) shade(value);
        return seen;
    }),
    FUNCTION("System.Runtime.DependentHandle::InternalInitialize/2", [](Object* target, Object* dependent) -> void* {
        void* const at = newPlace(target, Hold::Weak);
        const Dependent both{handleOf(at), newHandle(dependent, Hold::Strong)};
        const std::lock_guard guard(placesLock);
        dependents[at] = both;
        return at;
    }),
    FUNCTION("System.Runtime.DependentHandle::InternalGetDependent/1", [](void* at) -> Object* {
        const Dependent both = dependentOf(at);
        return handleTarget(both.primary) ? handleTarget(both.secondary) : nullptr;
    }),
    FUNCTION("System.Runtime.DependentHandle::InternalGetTargetAndDependent/2", [](void* at, Object** dependent) -> Object* {
        const Dependent both = dependentOf(at);
        Object* const target = handleTarget(both.primary);
        store(dependent, target ? handleTarget(both.secondary) : nullptr);
        return target;
    }),
    FUNCTION("System.Runtime.DependentHandle::InternalSetDependent/2", [](void* at, Object* value) -> void { setHandleTarget(dependentOf(at).secondary, value); }),
    FUNCTION("System.Runtime.DependentHandle::InternalSetTargetToNull/1", [](void* at) -> void { setHandleTarget(dependentOf(at).primary, nullptr); }),
    FUNCTION("System.Runtime.DependentHandle::InternalFree/1", [](void* at) -> void {
        freeHandle(dependentOf(at).secondary);
        {
            const std::lock_guard guard(placesLock);
            dependents.erase(at);
        }
        freePlace(at);
    }),

    FUNCTION("System.Runtime.InteropServices.Marshal::GetLastPInvokeError/0", []() -> i32 { return self()->error; }),
    FUNCTION("System.Runtime.InteropServices.Marshal::SetLastPInvokeError/1", [](i32 error) -> void { self()->error = error; }),
    FUNCTION("System.Runtime.InteropServices.Marshal::SizeOfHelper/2", [](Object* type, u8) -> i32 { return i32(nativeLayoutOf(typeIn(type)->cls)->size); }),
    FUNCTION("System.Runtime.InteropServices.Marshal::GetDelegateForFunctionPointerInternal/2", [](void* function, Object* type) -> Object* { return delegateFor(function, typeIn(type)->cls); }),
    FUNCTION("System.Runtime.InteropServices.Marshal::GetFunctionPointerForDelegateInternal/1", [](Object* delegate) -> void* { return functionFor(delegate); }),

    // Monitor
    FUNCTION("System.Threading.Monitor::Enter/1", [](Object* object) -> void { lockNow(object, -1, nullptr); }),
    FUNCTION("System.Threading.Monitor::ReliableEnter/2", [](Object* object, u8* taken) -> void { lockNow(object, -1, taken); }),
    FUNCTION("System.Threading.Monitor::ReliableEnterTimeout/3", [](Object* object, i32 milliseconds, u8* taken) -> void { lockNow(object, milliseconds, taken); }),
    FUNCTION("System.Threading.Monitor::Exit/1", [](Object* object) -> void { if (!object) raiseNull("obj"); if (!leave(object)) notOwner(); }),
    FUNCTION("System.Threading.Monitor::IsEnteredNative/1", [](Object* object) -> bool { return holds(object); }),
    FUNCTION("System.Threading.Monitor::ObjPulse/1", [](Object* object) -> void { if (!pulse(object, false)) notOwner(); }),
    FUNCTION("System.Threading.Monitor::ObjPulseAll/1", [](Object* object) -> void { if (!pulse(object, true)) notOwner(); }),
    FUNCTION("System.Threading.Monitor::ObjWait/2", [](i32 milliseconds, Object* object) -> bool {
        if (!holds(object)) notOwner();
        Object* const own = internalOf(self());
        changeState(own, WAITING, 0);
        const bool come = waitOn(object, milliseconds);
        changeState(own, 0, WAITING);
        return come;
    }),

    // WaitHandle
    FUNCTION("System.Threading.WaitHandle::WaitOneCore/2", [](sys::Handle handle, i32 milliseconds) -> i32 { return waitFor(&handle, 1, false, milliseconds); }),
    FUNCTION("System.Threading.WaitHandle::WaitMultipleIgnoringSyncContext/4", [](const sys::Handle* handles, i32 count, u8 all, i32 milliseconds) -> i32 { return waitFor(handles, count, all, milliseconds); }),
    FUNCTION("System.Threading.WaitHandle::SignalAndWaitNative/3", [](sys::Handle set, sys::Handle wait, i32 milliseconds) -> i32 {
        if (!sys::setEvent(set) && !sys::releaseMutex(set)) sys::releaseSemaphore(set, 1, nullptr);
        return waitFor(&wait, 1, false, milliseconds);
    }),

    // Interlocked, what the compiler does not put in place
    FUNCTION("System.Threading.Interlocked::ExchangeAdd(int&,int)", [](i32* at, i32 by) -> i32 { return std::atomic_ref<i32>(*at).fetch_add(by); }),
    FUNCTION("System.Threading.Interlocked::ExchangeAdd(long&,long)", [](i64* at, i64 by) -> i64 { return std::atomic_ref<i64>(*at).fetch_add(by); }),
    FUNCTION("System.Threading.Interlocked::Exchange(int&,int)", [](i32* at, i32 value) -> i32 { return std::atomic_ref<i32>(*at).exchange(value); }),
    FUNCTION("System.Threading.Interlocked::Exchange(long&,long)", [](i64* at, i64 value) -> i64 { return std::atomic_ref<i64>(*at).exchange(value); }),
    FUNCTION("System.Threading.Interlocked::CompareExchange(int&,int,int)", [](i32* at, i32 value, i32 old) -> i32 { std::atomic_ref<i32>(*at).compare_exchange_strong(old, value); return old; }),
    FUNCTION("System.Threading.Interlocked::CompareExchange(long&,long,long)", [](i64* at, i64 value, i64 old) -> i64 { std::atomic_ref<i64>(*at).compare_exchange_strong(old, value); return old; }),

    // Threads. The object of one is the only one it has.
    FUNCTION("System.Threading.Thread::GetCurrentThreadNative/0", []() -> Object* { return currentThread(); }),
    FUNCTION("System.Threading.Thread::InternalGetCurrentThread/0", []() -> void* { return handleFor(currentThread()); }),
    FUNCTION("System.Threading.Thread::Initialize/0", [](Object* thread) -> void { constructInternal(thread); }),
    FUNCTION("System.Threading.Thread::InternalFinalize/0", [](Object* thread) -> void { forgetThread(thread); }),
    FUNCTION("System.Threading.Thread::get_ManagedThreadId/0", [](Object* thread) -> i32 { return get<i32>(thread, threadField("managed_id")); }),
    FUNCTION("System.Threading.Thread::get_IsAlive/0", [](Object* thread) -> bool { return !(stateOf(thread) & (UNSTARTED | STOPPED)); }),
    FUNCTION("System.Threading.Thread::get_IsThreadPoolThread/0", [](Object* thread) -> bool { return threadOf(thread) && (stateOf(thread) & 0x100); }),
    FUNCTION("System.Threading.Thread::set_IsThreadPoolThread/1", [](Object* thread, u8 value) -> void { changeState(thread, value ? 0x100 : 0, value ? 0 : 0x100); }),
    FUNCTION("System.Threading.Thread::get_OptimalMaxSpinWaitsPerSpinIteration/0", []() -> i32 { return 7; }),
    FUNCTION("System.Threading.Thread::IsBackgroundNative/0", [](Object* thread) -> bool { return stateOf(thread) & BACKGROUND; }),
    FUNCTION("System.Threading.Thread::SetBackgroundNative/1", [](Object* thread, u8 value) -> void { changeState(thread, value ? BACKGROUND : 0, value ? 0 : BACKGROUND); }),
    FUNCTION("System.Threading.Thread::GetPriorityNative/0", [](Object* thread) -> i32 { return get<i32>(thread, threadField("priority")); }),
    FUNCTION("System.Threading.Thread::SetPriorityNative/1", [](Object* thread, i32 value) -> void { thread->at<i32>(threadField("priority")->offset) = value; }),
    FUNCTION("System.Threading.Thread::GetThreadStateNative/0", [](Object* thread) -> i32 { return i32(stateOf(thread) & 0xFF); }),
    FUNCTION("System.Threading.Thread::Interrupt/0", [](Object* thread) -> void {
        const Guard guard(threadLock);
        if (Thread* const other = threadOf(thread)) interrupt(other);
    }),
    FUNCTION("System.Threading.Thread::Join(int)", [](Object* thread, i32 milliseconds) -> bool { return join(thread, milliseconds); }),
    FUNCTION("System.Threading.Thread::SleepInternal/1", [](i32 milliseconds) -> void {
        if (!milliseconds) return sys::yield();
        static const sys::Handle never = sys::newEvent(true, false, nullptr, 0, nullptr);
        waitFor(&never, 1, false, milliseconds);
    }),
    FUNCTION("System.Threading.Thread::SpinWaitInternal/1", [](i32 times) -> void { for (i32 n = 0; n < times; n++) std::atomic_signal_fence(std::memory_order_seq_cst); }),

    // Numbers
#define REAL(type, cls, name, function) \
    FUNCTION("System." cls "::" name "/1", [](type value) -> type { return function(value); })
    REAL(double, "Math", "Acos", ::acos), REAL(double, "Math", "Acosh", ::acosh), REAL(double, "Math", "Asin", ::asin), REAL(double, "Math", "Asinh", ::asinh),
    REAL(double, "Math", "Atan", ::atan), REAL(double, "Math", "Atanh", ::atanh), REAL(double, "Math", "Cbrt", ::cbrt),
    REAL(double, "Math", "Cos", ::cos), REAL(double, "Math", "Cosh", ::cosh), REAL(double, "Math", "Exp", ::exp),
    REAL(double, "Math", "Log", ::log), REAL(double, "Math", "Log10", ::log10), REAL(double, "Math", "Log2", ::log2), REAL(double, "Math", "Sin", ::sin),
    REAL(double, "Math", "Sinh", ::sinh), REAL(double, "Math", "Sqrt", ::sqrt), REAL(double, "Math", "Tan", ::tan), REAL(double, "Math", "Tanh", ::tanh),
    REAL(float, "MathF", "Acos", ::acosf), REAL(float, "MathF", "Acosh", ::acoshf), REAL(float, "MathF", "Asin", ::asinf), REAL(float, "MathF", "Asinh", ::asinhf),
    REAL(float, "MathF", "Atan", ::atanf), REAL(float, "MathF", "Atanh", ::atanhf), REAL(float, "MathF", "Cbrt", ::cbrtf), REAL(float, "MathF", "Ceiling", ::ceilf),
    REAL(float, "MathF", "Cos", ::cosf), REAL(float, "MathF", "Cosh", ::coshf), REAL(float, "MathF", "Exp", ::expf), REAL(float, "MathF", "Floor", ::floorf),
    REAL(float, "MathF", "Log", ::logf), REAL(float, "MathF", "Log10", ::log10f), REAL(float, "MathF", "Log2", ::log2f), REAL(float, "MathF", "Sin", ::sinf),
    REAL(float, "MathF", "Sinh", ::sinhf), REAL(float, "MathF", "Sqrt", ::sqrtf), REAL(float, "MathF", "Tan", ::tanf), REAL(float, "MathF", "Tanh", ::tanhf),
#undef REAL
    // Math has these for decimal as well, which is the library's own work.
    FUNCTION("System.Math::Ceiling(double)", [](double value) -> double { return ::ceil(value); }),
    FUNCTION("System.Math::Floor(double)", [](double value) -> double { return ::floor(value); }),
    FUNCTION("System.Math::Atan2/2", [](double y, double x) -> double { return ::atan2(y, x); }),
    FUNCTION("System.Math::Pow/2", [](double x, double y) -> double { return ::pow(x, y); }),
    FUNCTION("System.Math::FusedMultiplyAdd/3", [](double x, double y, double z) -> double { return ::fma(x, y, z); }),
    FUNCTION("System.Math::ModF/2", [](double x, double* whole) -> double { return ::modf(x, whole); }),
    FUNCTION("System.Math::SinCos/3", [](double x, double* sine, double* cosine) -> void { *sine = ::sin(x); *cosine = ::cos(x); }),
    FUNCTION("System.MathF::Atan2/2", [](float y, float x) -> float { return ::atan2f(y, x); }),
    FUNCTION("System.MathF::Pow/2", [](float x, float y) -> float { return ::powf(x, y); }),
    FUNCTION("System.MathF::FusedMultiplyAdd/3", [](float x, float y, float z) -> float { return ::fmaf(x, y, z); }),
    FUNCTION("System.MathF::ModF/2", [](float x, float* whole) -> float { return ::modff(x, whole); }),
    FUNCTION("System.MathF::SinCos/3", [](float x, float* sine, float* cosine) -> void { *sine = ::sinf(x); *cosine = ::cosf(x); }),
};

const Entry qcalls[] = {
    FUNCTION("Buffer_MemMove", [](void* to, const void* from, uptr size) -> void { help::copy(to, from, size); }),
    FUNCTION("Buffer_Clear", [](void* at, uptr size) -> void { help::fill(at, 0, size); }),
    FUNCTION("Environment_GetProcessorCount", []() -> i32 { return sys::cores(); }),
    FUNCTION("Environment_Exit", [](i32 code) -> void { exitCode = code; endProgram(); }),
    FUNCTION("Enum_GetValuesAndNames", [](OfType type, Back values, Back names, i32 wanted) -> void { enumNames(type, values, names, wanted); }),
    FUNCTION("ExceptionNative_GetMessageFromNativeResources", [](i32, Back message) -> void { give(message, newString("Exception of type was thrown.")); }),
    FUNCTION("MethodTable_AreTypesEquivalent", [](const void*, const void*) -> i32 { return 0; }),
    FUNCTION("Interlocked_MemoryBarrierProcessWide", []() -> void { std::atomic_thread_fence(std::memory_order_seq_cst); }),
    FUNCTION("ReflectionInvocation_RunClassConstructor", [](OfType type) -> void { runStaticInit(classAt(type.table)); }),
    FUNCTION("ReflectionSerialization_GetUninitializedObject", [](OfType type, Back to) -> void { give(to, newObject(classAt(type.table))); }),

    FUNCTION("RuntimeTypeHandle_ConstructName", [](OfType type, i32 flags, Back to) -> void { constructName(type, flags, to); }),
    FUNCTION("RuntimeTypeHandle_Instantiate", [](OfType type, void* const* tables, i32 count, Back to) -> void { give(to, typeObject(&withArguments(type, tables, count)->type)); }),
    FUNCTION("RuntimeTypeHandle_CreateInstanceForAnotherGenericParameter", [](OfType type, void* const* tables, i32 count, Back to) -> void { give(to, construct(withArguments(type, tables, count))); }),
    FUNCTION("RuntimeTypeHandle_GetGenericTypeDefinition", [](OfType type, Back to) -> void {
        Class* const cls = typeAt(type.table)->cls;
        give(to, typeObject(&(cls->definition ? cls->definition : cls)->type));
    }),
    FUNCTION("RuntimeTypeHandle_GetInstantiation", [](OfType type, Back to, i32 runtime) -> void {
        const Class* const cls = typeAt(type.table)->cls;
        if (!cls->arguments.count) return give(to, nullptr);
        Array* const all = newArray(runtime ? known.runtimeType : findKnown("System", "Type"), cls->arguments.count);
        give(to, all);
        for (u32 n = 0; n < cls->arguments.count; n++) store(&all->items<Object*>()[n], typeObject(cls->arguments[n]));
    }),
    FUNCTION("RuntimeTypeHandle_MakeSZArray", [](OfType type, Back to) -> void { give(to, typeObject(&arrayOf(typeAt(type.table)->cls)->type)); }),
    FUNCTION("RuntimeTypeHandle_MakeArray", [](OfType type, i32 rank, Back to) -> void { give(to, typeObject(&arrayOf(typeAt(type.table)->cls, u32(rank))->type)); }),
    FUNCTION("RuntimeTypeHandle_MakeByRef", [](OfType type, Back to) -> void { give(to, typeObject(&typeAt(type.table)->cls->byref)); }),
    FUNCTION("RuntimeTypeHandle_MakePointer", [](OfType type, Back to) -> void { give(to, typeObject(&pointerTo(typeAt(type.table))->type)); }),

    FUNCTION("ThreadNative_Start", [](OfThread thread, i32 stackSize, i32 priority, const char16* name) -> void { startThreadNative(thread, stackSize, priority, name); }),
    FUNCTION("ThreadNative_YieldThread", []() -> i32 { sys::yield(); return 1; }),
    FUNCTION("ThreadNative_GetCurrentOSThreadId", []() -> u64 { return sys::threadId(); }),
    FUNCTION("ThreadNative_InformThreadNameChange", [](OfThread, const char16* name, i32 length) -> void { if (name) sys::nameThread(toUtf8(name, size_t(length)).c_str()); }),

    FUNCTION("GCInterface_Collect", [](i32, i32) -> void { collect(true); }),
    FUNCTION("GCInterface_GetTotalMemory", []() -> i64 { return i64(usedBytes()); }),
    FUNCTION("GCInterface_WaitForPendingFinalizers", []() -> void { waitForFinalizers(); }),

    FUNCTION("NativeLibrary_LoadFromPath", [](const char16* path, i32 throws) -> void* {
        std::string why;
        void* const library = sys::loadLibrary(toUtf8(path, std::char_traits<char16>::length(path)).c_str(), &why);
        if (!library && throws) raise("DllNotFoundException", kept(why));
        return library;
    }),
    FUNCTION("NativeLibrary_LoadByName", [](const char16* name, OfType, i32, u32, i32 throws) -> void* {
        std::string why;
        void* const library = sys::loadLibrary(toUtf8(name, std::char_traits<char16>::length(name)).c_str(), &why);
        if (!library && throws) raise("DllNotFoundException", kept(why));
        return library;
    }),
    FUNCTION("NativeLibrary_GetSymbol", [](void* library, const char16* name, i32 throws) -> void* {
        const std::string text = toUtf8(name, std::char_traits<char16>::length(name));
        void* const found = sys::findSymbol(library, text.c_str());
        if (!found && throws) raise("EntryPointNotFoundException", kept(text));
        return found;
    }),
    FUNCTION("NativeLibrary_FreeLib", [](void*) -> void {}),

    FUNCTION("ReflectionInvocation_RunModuleConstructor", [](OfType) -> void {}),
    FUNCTION("ObjectNative_GetMonitorLockContentionCount", []() -> i64 { return 0; }),

    // On Linux the library asks the engine for what Windows' kernel has. It reads why a call failed
    // from errno, as the numbers Windows has for that.
    FUNCTION("GetEnvironmentVariableW", [](const char16* name, char16* buffer, u32 size) -> u32 {
        std::string value;
        if (!name || !sys::variable(toUtf8(name, std::char_traits<char16>::length(name)).c_str(), value)) {
            sys::setLastError(203);                  // ERROR_ENVVAR_NOT_FOUND
            return 0;
        }
        const std::u16string wide = toUtf16(value);
        sys::setLastError(0);
        if (wide.size() + 1 > size) return u32(wide.size() + 1);
        memcpy(buffer, wide.c_str(), (wide.size() + 1) * 2);
        return u32(wide.size());
    }),
    FUNCTION("SetEnvironmentVariableW", [](const char16* name, const char16* value) -> i32 {
        if (!name) return 0;
        const std::string key = toUtf8(name, std::char_traits<char16>::length(name));
        const std::string text = value ? toUtf8(value, std::char_traits<char16>::length(value)) : std::string();
        sys::setVariable(key.c_str(), value ? text.c_str() : nullptr);
        return 1;
    }),
    FUNCTION("GetEnvironmentStringsW", []() -> char16* {
        std::u16string all;
        for (const std::string& name : sys::variables()) {
            std::string value;
            if (!sys::variable(name.c_str(), value)) continue;
            all += toUtf16(name + "=" + value);
            all += u'\0';
        }
        all += u'\0';
        auto* const block = static_cast<char16*>(sys::allocateNative(all.size() * 2));
        memcpy(block, all.data(), all.size() * 2);
        return block;
    }),
    FUNCTION("FreeEnvironmentStringsW", [](char16* block) -> i32 { sys::freeNative(block); return 1; }),
    FUNCTION("FormatMessageW", [](i32, void*, u32, i32, void*, i32, void*) -> i32 { return 0; }),
    FUNCTION("CreateEventExW", [](void*, const char16* name, u32 flags, u32) -> sys::Handle {
        i32 error = 0;
        const int length = name ? int(std::char_traits<char16>::length(name)) : 0;
        const sys::Handle made = sys::newEvent(flags & 1, flags & 2, name, length, &error);
        self()->error = error;
        return made;
    }),
    FUNCTION("CreateMutexExW", [](void*, const char16* name, u32 flags, u32) -> sys::Handle {
        bool made = false;
        return sys::newMutex(flags & 1, name, name ? int(std::char_traits<char16>::length(name)) : 0, &made);
    }),
    FUNCTION("CreateSemaphoreExW", [](void*, i32 count, i32 most, const char16* name, u32, u32) -> sys::Handle {
        i32 error = 0;
        return sys::newSemaphore(count, most, name, name ? int(std::char_traits<char16>::length(name)) : 0, &error);
    }),
    FUNCTION("SetEvent", [](sys::Handle handle) -> i32 { return sys::setEvent(handle); }),
    FUNCTION("ResetEvent", [](sys::Handle handle) -> i32 { return sys::resetEvent(handle); }),
    FUNCTION("ReleaseMutex", [](sys::Handle handle) -> i32 { return sys::releaseMutex(handle); }),
    FUNCTION("ReleaseSemaphore", [](sys::Handle handle, i32 count, i32* before) -> i32 { return sys::releaseSemaphore(handle, count, before); }),
    FUNCTION("CloseHandle", [](sys::Handle handle) -> i32 { sys::close(handle); return 1; }),
};

template <size_t N> std::unordered_map<std::string, void*> mapOf(const Entry (&all)[N]) {
    std::unordered_map<std::string, void*> map;
    for (const Entry& one : all) map.emplace(one.name, one.function);
    return map;
}
const std::unordered_map<std::string, void*>& internalMap() { static const auto map = mapOf(internals); return map; }
const std::unordered_map<std::string, void*>& qcallMap() { static const auto map = mapOf(qcalls); return map; }

// The name an import of the module "QCall" has there; empty for every other method.
std::string qcallName(const Method* method) {
    Image* const image = method->cls->image;
    const u32 row = image->find(IMPL_MAP, column::MAP_MEMBER, encode(Coded::MemberForwarded, method->token));
    if (!row || !same(image->text(MODULE_REF, image->get(IMPL_MAP, row, column::MAP_SCOPE), 0), "QCall")) return {};
    return image->text(IMPL_MAP, row, column::MAP_NAME);
}

// "Space.Outer::Method": nested types go by the outermost one.
std::string keyOf(const Class* cls, const char* name) {
    if (cls->definition) cls = cls->definition;
    while (cls->outer) cls = cls->outer;
    return std::string(cls->space) + "." + cls->name + "::" + name;
}

u32 parameterCount(const Method* method) {
    const Blob blob = method->cls->image->blob(METHOD_DEF, method->token & 0xFFFFFF, column::METHOD_SIGNATURE);
    Reader reader{blob.data, blob.data + blob.size};
    if (reader.byte() & 0x10) reader.number();
    return reader.number();
}

} // namespace

bool owns(Class* cls, const Method* method) {
    if (method->isPInvoke()) return !qcallName(method).empty();
    // Those with types to choose are all put in place by the compiler.
    if (method->arguments) return false;
    const std::string key = keyOf(cls, method->name);
    if (internalMap().count(key + "/" + std::to_string(parameterCount(method)))) return true;
    // Those that are told apart by their parameters are internal calls already.
    return false;
}

void* find(Method* method) {
    const Method* const from = method->definition ? method->definition : method;
    if (const std::string name = qcallName(from); !name.empty()) {
        const auto found = qcallMap().find(name);
        return found == qcallMap().end() ? nullptr : found->second;
    }
    const std::string key = keyOf(method->cls, method->name);
    const Sig* const sig = method->signature();
    if (const auto found = internalMap().find(key + "(" + parametersOf(sig) + ")"); found != internalMap().end()) return found->second;
    const auto found = internalMap().find(key + "/" + std::to_string(sig->params.count));
    return found == internalMap().end() ? nullptr : found->second;
}

} // namespace clr::core
