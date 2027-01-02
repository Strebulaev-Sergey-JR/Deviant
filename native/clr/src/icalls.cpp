#include "icalls.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

#include "code.h"
#include "core.h"
#include "helpers.h"
#include "locks.h"
#include "marshal.h"
#include "program.h"
#include "reflection.h"
#include "standin.h"
#include "threads.h"

namespace clr {

// ---- Which function belongs to which method

namespace {
std::recursive_mutex internalLock;
std::unordered_map<std::string, Internal>& own() { static std::unordered_map<std::string, Internal> all; return all; }
std::unordered_map<std::string, const void*>& others() { static std::unordered_map<std::string, const void*> all; return all; }

const char* shortName(const Class* cls) {
    static const std::pair<Class**, const char*> all[] = {{&known.voidType, "void"}, {&known.boolean, "bool"}, {&known.character, "char"}, {&known.i1, "sbyte"},
        {&known.u1, "byte"}, {&known.i2, "int16"}, {&known.u2, "uint16"}, {&known.i4, "int"}, {&known.u4, "uint"}, {&known.i8, "long"}, {&known.u8, "ulong"},
        {&known.r4, "single"}, {&known.r8, "double"}, {&known.i, "intptr"}, {&known.u, "uintptr"}, {&known.string, "string"}, {&known.object, "object"}};
    for (const auto& [each, name] : all) if (*each == cls) return name;
    return nullptr;
}
void describe(std::string& out, const Type* type) {
    const Class* const cls = type->cls;
    if (const char* const name = shortName(cls)) out += name;
    else if (cls->isArray() || cls->type.el == El::Ptr) {
        describe(out, &cls->element->type);
        out += cls->type.el == El::Ptr ? "*" : cls->type.el == El::SzArray ? "[]" : "[" + std::string(size_t(cls->rank - 1), ',') + "]";
    } else out += nameOf(cls);
    if (type->byref) out += "&";
}
} // namespace

std::string parametersOf(const Sig* sig) {
    std::string all;
    for (u32 n = 0; n < sig->params.count; n++) { if (n) all += ','; describe(all, sig->params[n]); }
    return all;
}

namespace {

void* find(Method* method, bool* foreign) {
    Method* const from = method->definition ? method->definition : method;
    const std::string name = nameOf(from->cls) + "::" + from->name;
    const Sig* const sig = from->signature();
    const std::string whole = name + "(" + parametersOf(sig) + ")";
    // A text is made by the constructor itself in the old library, which takes no object.
    const bool makesText = known.mono2 && from->cls == known.string && from->isCtor();
    const size_t given = sig->params.count + (sig->hasThis && !makesText ? 1 : 0);
    const Guard guard(internalLock);
    *foreign = false;
    // Older class libraries name the classes of reflection otherwise, and ask the same of them.
    static const std::pair<const char*, const char*> older[] = {{"MonoMethod", "RuntimeMethodInfo"}, {"MethodBase", "RuntimeMethodInfo"}, {"MonoCMethod", "RuntimeConstructorInfo"},
        {"MonoField", "RuntimeFieldInfo"}, {"RtFieldInfo", "RuntimeFieldInfo"}, {"FieldInfo", "RuntimeFieldInfo"}, {"MonoPropertyInfo", "RuntimePropertyInfo"},
        {"MonoEventInfo", "RuntimeEventInfo"}, {"Assembly", "RuntimeAssembly"}, {"Module", "RuntimeModule"}, {"ParameterInfo", "RuntimeParameterInfo"}};
    std::vector<std::string> keys{whole, name};
    if (nameOf(from->cls) == "System.MonoType") for (const char* const is : {"System.RuntimeType::", "System.RuntimeTypeHandle::"}) keys.push_back(is + std::string(from->name));
    for (const auto& [was, is] : older) if (const std::string space = std::string("System.Reflection.") + was; nameOf(from->cls) == space) {
        const std::string other = std::string("System.Reflection.") + is + "::" + from->name;
        // The libraries of Unity 2019 ask by such names what newer ones ask, and lay the answer out as
        // those do. What is written down under the old name itself is for the library of old players.
        const auto at = known.mono2 ? keys.end() : keys.begin();
        keys.insert(at, {other + "(" + parametersOf(sig) + ")", other});
    }
    for (const std::string& key : keys) if (const auto found = own().find(key); found != own().end() && found->second.takes == given) return found->second.function;
    for (const std::string& key : {whole, name}) if (const auto found = others().find(key); found != others().end()) { *foreign = CLR_X86 || sys::isForeign(found->second); return const_cast<void*>(found->second); }
    return nullptr;
}
}

void addAlias(const char* name, const char* is) {
    const Guard guard(internalLock);
    if (const auto found = own().find(is); found != own().end()) own().emplace(name, Internal{name, found->second.function, found->second.takes});
}
void addInternals(const Internal* first, size_t count) {
    const Guard guard(internalLock);
    for (size_t n = 0; n < count; n++) own().emplace(first[n].name, first[n]);
}
void addInternalCall(const char* name, const void* function) {
    const Guard guard(internalLock);
    others()[name] = function;
}
static bool ofCore(const Method* method) { return known.core && method->cls->image == known.corlib->image; }
void* internalFor(Method* method, bool* foreign) {
    *foreign = false;
    void* const function = ofCore(method) ? core::find(method) : find(method, foreign);
    if (function) method->internal = function;
    return function;
}
bool hasInternal(Method* method) { bool foreign; return (ofCore(method) ? core::find(method) : find(method, &foreign)) != nullptr; }
bool isLibrary(const Image* image) {
    const std::string& name = image->assembly->name.name;
    for (const char* const one : {"mscorlib", "netstandard", "System", "Microsoft.CSharp"}) if (name == one) return true;
    for (const char* const one : {"System.", "Mono.", "I18N", "Microsoft.Win32."}) if (startsWith(name.c_str(), one)) return true;
    return false;
}

const u8* initialData(const Field* field, u32* size) {
    Image* const image = field->parent->image;
    const u32 row = image->find(FIELD_RVA, 1, field->token & 0xFFFFFF);
    if (!row) return nullptr;
    const u32 length = sizeOf(field->type);
    if (size) *size = length;
    return image->at(image->get(FIELD_RVA, row, 0), length);
}

GrowingList* newList(const std::vector<void*>& items) {
    // One piece, so that giving back the list gives back everything.
    auto* const list = static_cast<GrowingList*>(sys::allocateNative(sizeof(GrowingList) + items.size() * sizeof(void*) + 8));
    list->items = reinterpret_cast<void**>(list + 1);
    list->count = u32(items.size());
    if (!items.empty()) memcpy(list->items, items.data(), items.size() * sizeof(void*));
    return list;
}

namespace {

// ---- Arrays

bool isWhole(El el) { return el >= El::Bool && el <= El::U8; }
bool widens(El from, El to) {
    if (from == to) return true;
    const auto rank = [](El el) { return int(el); };
    switch (from) {
        case El::U1: return to == El::Char || (rank(to) >= rank(El::I2) && rank(to) <= rank(El::R8));
        case El::I1: return to == El::I2 || to == El::I4 || to == El::I8 || to == El::R4 || to == El::R8;
        case El::U2: case El::Char: return to == El::U2 || to == El::Char || (rank(to) >= rank(El::I4) && rank(to) <= rank(El::R8));
        case El::I2: return to == El::I4 || to == El::I8 || to == El::R4 || to == El::R8;
        case El::U4: return to == El::I8 || to == El::U8 || to == El::R4 || to == El::R8;
        case El::I4: return to == El::I8 || to == El::R4 || to == El::R8;
        case El::I8: case El::U8: return to == El::R4 || to == El::R8;
        case El::R4: return to == El::R8;
        default: return false;
    }
}
double realOf(El el, const void* at) {
    switch (el) {
        case El::I1: return *static_cast<const i8*>(at);
        case El::U1: case El::Bool: return *static_cast<const u8*>(at);
        case El::I2: return *static_cast<const i16*>(at);
        case El::U2: case El::Char: return *static_cast<const u16*>(at);
        case El::I4: return *static_cast<const i32*>(at);
        case El::U4: return *static_cast<const u32*>(at);
        case El::I8: return double(*static_cast<const i64*>(at));
        case El::U8: return double(*static_cast<const u64*>(at));
        case El::R4: return *static_cast<const float*>(at);
        default: return *static_cast<const double*>(at);
    }
}
i64 wholeOf(El el, const void* at) {
    switch (el) {
        case El::I1: return *static_cast<const i8*>(at);
        case El::U1: case El::Bool: return *static_cast<const u8*>(at);
        case El::I2: return *static_cast<const i16*>(at);
        case El::U2: case El::Char: return *static_cast<const u16*>(at);
        case El::I4: return *static_cast<const i32*>(at);
        case El::U4: return *static_cast<const u32*>(at);
        case El::I: case El::Ptr: case El::FnPtr: return *static_cast<const iptr*>(at);
        case El::U: return i64(*static_cast<const uptr*>(at));
        default: return *static_cast<const i64*>(at);
    }
}

void setItem(Array* array, Object* value, u64 at) {
    if (!array) raiseNull();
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
    if (own == element) return copyValue(to, value->value(), element);
    if (!own->valueType) raise("InvalidCastException", unfit);
    const El from = own->storage(), into = element->storage();
    if (element->enumType || own->type.el == El::Struct || !widens(from, into)) {
        if (from == into && own->enumType != element->enumType && isWhole(from)) return copyValue(to, value->value(), element);
        raise(own->type.el == El::Struct || into == El::Struct ? "InvalidCastException" : "ArgumentException", unfit);
    }
    if (into == El::R4) { *reinterpret_cast<float*>(to) = float(realOf(from, value->value())); return; }
    if (into == El::R8) { *reinterpret_cast<double*>(to) = realOf(from, value->value()); return; }
    const i64 whole = wholeOf(from, value->value());
    memcpy(to, &whole, element->valueSize());
}
Object* getItem(Array* array, u64 at) {
    if (at >= array->length) raise("IndexOutOfRangeException", "Index was outside the bounds of the array.");
    return box(array->cls()->element, array->data + at * array->cls()->elementSize);
}
u64 placeOf(Array* array, Array* indexes) {
    if (!indexes) raiseNull("indices");
    Class* const cls = array->cls();
    const u32 rank = std::max<u32>(cls->rank, 1);
    if (indexes->length != rank) raise("ArgumentException", "Only single dimensional arrays are supported for the requested action.");
    const i32* const all = indexes->items<i32>();
    if (!array->bounds) {
        if (all[0] < 0 || u64(all[0]) >= array->length) raise("IndexOutOfRangeException", "Index was outside the bounds of the array.");
        return u64(all[0]);
    }
    u64 at = 0;
    for (u32 n = 0; n < rank; n++) {
        const i64 index = i64(all[n]) - array->bounds[n].lower;
        if (index < 0 || index >= array->bounds[n].length) raise("IndexOutOfRangeException", "Index was outside the bounds of the array.");
        at = at * array->bounds[n].length + u64(index);
    }
    return at;
}
u32 rankOf(const Array* array) { return array->cls()->type.el == El::SzArray ? 1 : array->cls()->rank; }

bool fastCopy(Array* from, i32 start, Array* to, i32 at, i32 count) {
    Class *const a = from->cls(), *const b = to->cls();
    if (rankOf(from) != rankOf(to) || from->bounds || to->bounds) return false;
    if (start < 0 || at < 0 || count < 0 || u64(at) + u64(count) > to->length || u64(start) + u64(count) > from->length) return false;
    Class *const x = a->element, *const y = b->element;
    if (x->valueType) {
        if (!y->valueType || (x != y && !(x->valueSize() == y->valueSize() && isWhole(x->storage()) && isWhole(y->storage()) && (x->storage() == y->storage() || (x->enumType || y->enumType))))) return false;
    } else {
        if (y->valueType) return false;
        if (x != y && !assignable(x, y)) {
            // Each has to be looked at, but only when there is no other way than to look.
            if (!assignable(y, x)) return false;
            Object** const all = from->items<Object*>() + start;
            for (i32 n = 0; n < count; n++) if (all[n] && !isInstance(all[n], y)) return false;
        }
    }
    const size_t size = a->elementSize;
    memmove(to->data + size_t(at) * size, from->data + size_t(start) * size, size_t(count) * size);
    if (!y->valueType || y->hasPointers) shadeRange(to->data + size_t(at) * size, y, u64(count));
    return true;
}

u32 bytesOf(const Array* array) {
    const Class* const element = array->cls()->element;
    if (!element->valueType || element->type.el == El::Struct || element->type.el == El::Inst) return u32(-1);
    return u32(array->length * array->cls()->elementSize);
}

void readItem(Array* array, i32 at, void* to) {
    if (u32(at) >= array->length) raise("IndexOutOfRangeException");
    Class* const element = array->cls()->element;
    if (!element->valueType) return store(static_cast<Object**>(to), array->items<Object*>()[at]);
    copyValue(to, array->data + size_t(at) * array->cls()->elementSize, element);
}
void writeItem(Array* array, i32 at, const void* from) {
    if (u32(at) >= array->length) raise("IndexOutOfRangeException");
    if (!array->cls()->element->valueType) return setItem(array, *static_cast<Object* const*>(from), u32(at));
    copyValue(array->data + size_t(at) * array->cls()->elementSize, from, array->cls()->element);
}

const Internal arrays[] = {
    INTERNAL("System.Array::GetRank", (Array* array) -> i32 { return i32(rankOf(array)); }),
    INTERNAL("System.Array::GetLength", (Array* array, i32 n) -> i32 {
        if (n < 0 || u32(n) >= rankOf(array)) raise("IndexOutOfRangeException");
        return array->bounds ? i32(array->bounds[n].length) : i32(array->length);
    }),
    INTERNAL("System.Array::GetLowerBound", (Array* array, i32 n) -> i32 {
        if (n < 0 || u32(n) >= rankOf(array)) raise("IndexOutOfRangeException");
        return array->bounds ? array->bounds[n].lower : 0;
    }),
    INTERNAL("System.Array::GetValue", (Array* array, Array* indexes) -> Object* { return getItem(array, placeOf(array, indexes)); }),
    INTERNAL("System.Array::SetValue", (Array* array, Object* value, Array* indexes) -> void { setItem(array, value, placeOf(array, indexes)); }),
    INTERNAL("System.Array::GetValueImpl", (Array* array, i32 at) -> Object* { return getItem(array, u32(at)); }),
    INTERNAL("System.Array::SetValueImpl", (Array* array, Object* value, i32 at) -> void { setItem(array, value, u32(at)); }),
    INTERNAL("System.Array::GetGenericValueImpl", (Array* array, i32 at, void* to) -> void { readItem(array, at, to); }),
    INTERNAL("System.Array::GetGenericValue_icall", (Array** array, i32 at, void* to) -> void { readItem(*array, at, to); }),
    INTERNAL("System.Array::SetGenericValueImpl", (Array* array, i32 at, void* from) -> void { writeItem(array, at, from); }),
    INTERNAL("System.Array::SetGenericValue_icall", (Array** array, i32 at, void* from) -> void { writeItem(*array, at, from); }),
    INTERNAL("System.Array::FastCopy", (Array* from, i32 start, Array* to, i32 at, i32 count) -> bool { return fastCopy(from, start, to, at, count); }),
    INTERNAL("System.Array::CreateInstanceImpl", (Object* type, Array* lengths, Array* bounds) -> Object* {
        Class* const element = typeFrom(type)->cls;
        const u32 rank = u32(lengths->length);
        if (rank > 32) raise("TypeLoadException");
        bool plain = rank == 1;
        if (bounds) for (u64 n = 0; n < bounds->length; n++) plain &= bounds->items<i32>()[n] == 0;
        Class* const cls = plain ? arrayOf(element) : arrayOf(element, rank);
        return newArray(cls, lengths->items<u32>(), bounds ? bounds->items<i32>() : nullptr);
    }),
    INTERNAL("System.Array::ClearInternal", (Array* array, i32 at, i32 count) -> void { memset(array->data + size_t(at) * array->cls()->elementSize, 0, size_t(count) * array->cls()->elementSize); }),
    INTERNAL("System.Buffer::InternalBlockCopy", (Array* from, i32 start, Array* to, i32 at, i32 count) -> bool {
        const u32 a = bytesOf(from), b = bytesOf(to);
        if (a == u32(-1) || b == u32(-1) || u32(start) > a || u32(count) > a - u32(start) || u32(at) > b || u32(count) > b - u32(at)) return false;
        memmove(to->data + at, from->data + start, u32(count));
        return true;
    }),
    INTERNAL("System.Buffer::_ByteLength", (Array* array) -> i32 { return i32(bytesOf(array)); }),
    INTERNAL("System.Buffer::InternalMemcpy", (void* to, const void* from, i32 count) -> void { memcpy(to, from, u32(count)); }),
    INTERNAL("System.Runtime.RuntimeImports::ZeroMemory", (void* at, u32 count) -> void { memset(at, 0, count); }),
    INTERNAL("System.Runtime.RuntimeImports::Memmove", (void* to, const void* from, u32 count) -> void { memmove(to, from, count); }),
    INTERNAL("System.Runtime.RuntimeImports::Memmove_wbarrier", (void* to, const void* from, u32 count, Type* type) -> void {
        const bool reference = !type->cls->valueType;
        const u32 size = reference ? u32(sizeof(void*)) : type->cls->valueSize();
        memmove(to, from, size_t(count) * size);
        if (reference || type->cls->hasPointers) shadeRange(to, type->cls, count);
    }),
    INTERNAL("System.Runtime.CompilerServices.RuntimeHelpers::InitializeArray", (Array* array, Field* field) -> void {
        if (!array || !field) raiseNull("array");
        u32 size = 0;
        const u8* const data = initialData(field, &size);
        const size_t want = array->length * array->cls()->elementSize;
        if (!data || want > size) raise("ArgumentException", "The field handle has no data for this array.");
        memcpy(array->data, data, want);
    }),
    INTERNAL("System.Runtime.CompilerServices.RuntimeHelpers::get_OffsetToStringData", () -> i32 { return STRING_CHARS; }),
    INTERNAL("System.Runtime.CompilerServices.RuntimeHelpers::GetObjectValue", (Object* object) -> Object* { return object && object->cls()->valueType ? clone(object) : object; }),
    INTERNAL("System.Runtime.CompilerServices.RuntimeHelpers::RunClassConstructor", (Type* type) -> void { if (!type) raiseNull("type"); if (!needTable(type->cls)) raiseMissing(); runStaticInit(type->cls); }),
    INTERNAL("System.Runtime.CompilerServices.RuntimeHelpers::SufficientExecutionStack", () -> bool { return static_cast<const u8*>(__builtin_frame_address(0)) - self()->low > 128 << 10; }),
    INTERNAL("System.Runtime.CompilerServices.RuntimeHelpers::RunModuleConstructor", (Image* image) -> void {
        if (Class* const cls = classFromToken(image, TYPE_DEF << 24 | 1)) runStaticInit(cls);
    }),
};

// ---- Strings, numbers, values

i32 hashOf(Object* object) {
    // Objects stay where they are, so the address does.
    const u64 at = u64(uintptr_t(object)) >> 4;
    return i32(u32(at * 2654435761u) >> 2);
}

i64 enumValue(Object* object) { return wholeOf(object->cls()->storage(), object->value()); }

bool enumNames(Object* type, Array** values, Array** names) {
    Class* const cls = typeFrom(type)->cls;
    if (!cls->enumType || !needFields(cls)) raise("ArgumentException", "Type provided must be an Enum.");
    std::vector<const Field*> all;
    for (const Field& field : cls->fields) if (field.isStatic() && field.isLiteral()) all.push_back(&field);
    Array* const numbers = newArray(known.u8, all.size());
    store(reinterpret_cast<Object**>(values), static_cast<Object*>(numbers));
    Array* const texts = newArray(known.string, all.size());
    store(reinterpret_cast<Object**>(names), static_cast<Object*>(texts));
    bool sorted = true;
    for (size_t n = 0; n < all.size(); n++) {
        store(&texts->items<Object*>()[n], static_cast<Object*>(newString(all[n]->name)));
        Object* const value = constantOf(cls->image, all[n]->token, all[n]->type);
        numbers->items<i64>()[n] = value ? enumValue(value) : 0;
        if (n && numbers->items<u64>()[n - 1] > numbers->items<u64>()[n]) sorted = false;
    }
    return sorted;
}

template <class F> void eachValueField(Class* cls, F each) { for (const Field& field : cls->fields) if (!field.isStatic()) each(field); }

// Objects for the class library. They are in one of them from the start, since the collector does not
// look into the memory of C++.
class Gathered {
public:
    explicit Gathered(size_t most) : most_(most) {}
    void add(Object* one) {
        if (!all_) all_ = newArray(known.object, most_);
        store(&all_->items<Object*>()[count_++], one);
    }
    // Whether there are any.
    bool give(Array** to) const {
        if (!count_) return false;
        Array* const whole = newArray(known.object, count_);
        for (size_t n = 0; n < count_; n++) store(&whole->items<Object*>()[n], all_->items<Object*>()[n]);
        store(reinterpret_cast<Object**>(to), static_cast<Object*>(whole));
        return true;
    }
private:
    size_t most_, count_ = 0;
    Array* all_ = nullptr;
};

bool equalValues(Object* a, Object* b, Array** rest) {
    if (!b) return false;
    Class* const cls = a->cls();
    if (cls != b->cls()) return false;
    Gathered all(size_t(cls->fields.count) * 2);
    bool equal = true;
    eachValueField(cls, [&](const Field& field) {
        if (!equal) return;
        const u8 *const x = reinterpret_cast<u8*>(a) + field.offset, *const y = reinterpret_cast<u8*>(b) + field.offset;
        if (isReference(field.type)) {
            Object *const p = *reinterpret_cast<Object* const*>(x), *const q = *reinterpret_cast<Object* const*>(y);
            if (p == q) return;
            if (!p || !q) { equal = false; return; }
            all.add(p);
            all.add(q);
            return;
        }
        const El el = field.type->cls->storage();
        const u32 size = sizeOf(field.type);
        if (el == El::Struct || el == El::Inst) {
            if (field.type->cls->blittable && !memcmp(x, y, size)) return;
            all.add(box(field.type->cls, x));
            all.add(box(field.type->cls, y));
            return;
        }
        if (el == El::R4 || el == El::R8) { const double p = realOf(el, x), q = realOf(el, y); equal &= p == q || (std::isnan(p) && std::isnan(q)); return; }
        equal &= !memcmp(x, y, size);
    });
    return equal && !all.give(rest);
}

i32 hashValues(Object* object, Array** rest) {
    u32 hash = u32(hashOf(reinterpret_cast<Object*>(object->cls())));
    Gathered all(object->cls()->fields.count);
    eachValueField(object->cls(), [&](const Field& field) {
        u8* const at = reinterpret_cast<u8*>(object) + field.offset;
        if (isReference(field.type)) { if (Object* const one = *reinterpret_cast<Object**>(at)) all.add(one); return; }
        const El el = field.type->cls->storage();
        if (el == El::Struct || el == El::Inst || el == El::R4 || el == El::R8) { all.add(box(field.type->cls, at)); return; }
        const i64 value = wholeOf(el, at);
        hash ^= u32(value) ^ u32(u64(value) >> 32 & (value < 0 ? 0 : ~0u));
    });
    all.give(rest);
    return i32(hash);
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat-nonliteral"
i32 writeDouble(double value, const char* pattern, char* out, i32 room) { return snprintf(out, size_t(room), pattern, value); }
#pragma clang diagnostic pop

// The digits of a number, and where its point is.
void digitsOf(char* out, i32 room, double value, i32 count, i32* point, i32* negative) {
    char text[360];
    count = std::min({count, room - 1, 340});
    *negative = std::signbit(value);
    *point = 0;
    if (count < 1) { if (room > 0) *out = 0; return; }
    snprintf(text, sizeof(text), "%.*e", count - 1, std::fabs(value));
    // One digit, the point, the others, and then the power of ten.
    out[0] = text[0];
    if (count > 1) memcpy(out + 1, text + 2, size_t(count - 1));
    out[count] = 0;
    if (value != 0) *point = atoi(strchr(text, 'e') + 1) + 1;
}

const Internal values[] = {
    INTERNAL("System.Runtime.RuntimeImports::_ecvt_s", (char* out, i32 room, double value, i32 count, i32* point, i32* negative) -> void { digitsOf(out, room, value, count, point, negative); }),
    INTERNAL("System.Object::GetType", (Object* object) -> Object* { return help::typeOf(object); }),
    INTERNAL("System.Object::MemberwiseClone", (Object* object) -> Object* { return clone(object); }),
    INTERNAL("System.Object::InternalGetHashCode", (Object* object) -> i32 { return object ? hashOf(object) : 0; }),
    INTERNAL("System.ValueType::InternalEquals", (Object* a, Object* b, Array** rest) -> bool { return equalValues(a, b, rest); }),
    INTERNAL("System.ValueType::InternalGetHashCode", (Object* object, Array** rest) -> i32 { return hashValues(object, rest); }),
    INTERNAL("System.String::FastAllocateString", (i32 length) -> Object* { return newString(length); }),
    INTERNAL("System.String::InternalIsInterned", (String* text) -> Object* { return intern(text, false); }),
    INTERNAL("System.String::InternalIntern", (String* text) -> Object* { return intern(text, true); }),
    INTERNAL("System.Enum::InternalCompareTo", (Object* a, Object* b) -> i32 {
        if (!b) return 1;
        if (a->cls() != b->cls()) return 2;
        const El el = a->cls()->storage();
        const i64 x = enumValue(a), y = enumValue(b);
        if (el == El::U8 || el == El::U) return u64(x) == u64(y) ? 0 : u64(x) < u64(y) ? -1 : 1;
        return x == y ? 0 : x < y ? -1 : 1;
    }),
    INTERNAL("System.Enum::InternalGetUnderlyingType", (Object* type) -> Object* { return typeObject(&enumBase(typeFrom(type)->cls)->type); }),
    INTERNAL("System.Enum::GetEnumValuesAndNames", (Object* type, Array** all, Array** names) -> bool { return enumNames(type, all, names); }),
    INTERNAL("System.Enum::InternalBoxEnum", (Object* type, i64 value) -> Object* { return box(typeFrom(type)->cls, &value); }),
    INTERNAL("System.Enum::get_value", (Object* object) -> Object* { return object ? box(enumBase(object->cls()), object->value()) : nullptr; }),
    INTERNAL("System.Enum::InternalHasFlag", (Object* object, Object* flags) -> bool { const i64 want = enumValue(flags); return (enumValue(object) & want) == want; }),
    INTERNAL("System.Enum::get_hashcode", (Object* object) -> i32 { const i64 value = enumValue(object); return i32(value) ^ (object->cls()->valueSize() == 8 ? i32(value >> 32) : 0); }),
    INTERNAL("Interop/Sys::DoubleToString", (double value, const char* pattern, char* out, i32 room) -> i32 { return writeDouble(value, pattern, out, room); }),
#define MATH(name, function) \
    INTERNAL("System.Math::" name, (double a) -> double { return std::function(a); }), INTERNAL("System.MathF::" name, (float a) -> float { return std::function(a); })
    MATH("Acos", acos), MATH("Acosh", acosh), MATH("Asin", asin), MATH("Asinh", asinh), MATH("Atan", atan), MATH("Atanh", atanh), MATH("Cbrt", cbrt), MATH("Ceiling", ceil),
    MATH("Cos", cos), MATH("Cosh", cosh), MATH("Exp", exp), MATH("Floor", floor), MATH("Log", log), MATH("Log10", log10), MATH("Sin", sin), MATH("Sinh", sinh),
    MATH("Sqrt", sqrt), MATH("Tan", tan), MATH("Tanh", tanh), MATH("Round", nearbyint),
#undef MATH
    INTERNAL("System.Math::Atan2", (double a, double b) -> double { return std::isinf(a) && std::isinf(b) ? NAN : std::atan2(a, b); }),
    INTERNAL("System.MathF::Atan2", (float a, float b) -> float { return std::isinf(a) && std::isinf(b) ? NAN : std::atan2(a, b); }),
    INTERNAL("System.Math::Pow", (double a, double b) -> double { return std::isnan(a) || std::isnan(b) || (std::fabs(a) == 1 && std::isinf(b)) ? NAN : std::pow(a, b); }),
    INTERNAL("System.MathF::Pow", (float a, float b) -> float { return std::isnan(a) || std::isnan(b) || (std::fabs(a) == 1 && std::isinf(b)) ? NAN : std::pow(a, b); }),
    INTERNAL("System.Math::FMod", (double a, double b) -> double { return std::fmod(a, b); }),
    INTERNAL("System.MathF::FMod", (float a, float b) -> float { return std::fmod(a, b); }),
    INTERNAL("System.Math::ModF", (double a, double* whole) -> double { return std::modf(a, whole); }),
    INTERNAL("System.MathF::ModF", (float a, float* whole) -> float { return std::modf(a, whole); }),
    INTERNAL("System.Math::Abs(double)", (double a) -> double { return std::fabs(a); }),
    INTERNAL("System.Math::Abs(single)", (float a) -> float { return std::fabs(a); }),
    INTERNAL("System.Math::SplitFractionDouble", (double* value) -> double { return std::modf(*value, value); }),
};

// ---- The collector

const Internal memory[] = {
    INTERNAL("System.GC::GetCollectionCount", (i32) -> i32 { return collections(); }),
    INTERNAL("System.GC::GetMaxGeneration", () -> i32 { return 0; }),
    INTERNAL("System.GC::InternalCollect", (i32) -> void { collect(true); }),
    INTERNAL("System.GC::RecordPressure", (i64) -> void {}),
    INTERNAL("System.GC::register_ephemeron_array", (Array* array) -> void { addEphemerons(array); }),
    INTERNAL("System.GC::get_ephemeron_tombstone", () -> Object* { return tombstone; }),
    INTERNAL("System.GC::GetAllocatedBytesForCurrentThread", () -> i64 { return i64(self()->allocated); }),
    INTERNAL("System.GC::GetGeneration", (Object*) -> i32 { return 0; }),
    INTERNAL("System.GC::WaitForPendingFinalizers", () -> void { waitForFinalizers(); }),
    INTERNAL("System.GC::_SuppressFinalize", (Object* object) -> void { wantFinalizer(object, false); }),
    INTERNAL("System.GC::_ReRegisterForFinalize", (Object* object) -> void { wantFinalizer(object, true); }),
    INTERNAL("System.GC::GetTotalMemory", (bool full) -> i64 { if (full) collect(true); return i64(usedBytes()); }),
    INTERNAL("System.Runtime.InteropServices.GCHandle::CheckCurrentDomain", (u32) -> bool { return true; }),
    INTERNAL("System.Runtime.InteropServices.GCHandle::GetTarget", (u32 handle) -> Object* { return handleTarget(handle); }),
    INTERNAL("System.Runtime.InteropServices.GCHandle::GetTargetHandle", (Object* object, u32 handle, i32 kind) -> u32 {
        if (!handle) return newHandle(object, kind == 0 ? Hold::Weak : kind == 1 ? Hold::WeakLong : kind == 3 ? Hold::Pinned : Hold::Strong);
        setHandleTarget(handle, object);
        return handle;
    }),
    INTERNAL("System.Runtime.InteropServices.GCHandle::FreeHandle", (u32 handle) -> void { freeHandle(handle); }),
    INTERNAL("System.Runtime.InteropServices.GCHandle::GetAddrOfPinnedObject", (u32 handle) -> void* {
        if (handleHold(handle) != Hold::Pinned) return reinterpret_cast<void*>(-2);
        Object* const object = handleTarget(handle);
        if (!object) return nullptr;
        if (object->cls() == known.string) return static_cast<String*>(object)->chars;
        return object->cls()->isArray() ? static_cast<void*>(static_cast<Array*>(object)->data) : object->value();
    }),
};

// ---- The program and the system around it

std::vector<std::string>& commandLine() { static std::vector<std::string> all; return all; }
std::mutex dataLock;
std::map<std::string, u32>& domainData() { static std::map<std::string, u32> all; return all; }

Object* setupOf() {
    static Object* const setup = [] {
        Class* const cls = KNOWN("System", "AppDomainSetup");
        Object* const made = permanent(newObject(cls));
        store(&made->at<Object*>(CLR_FIELD(cls, "application_base")->offset), static_cast<Object*>(newString(programFolder())));
        store(&made->at<Object*>(CLR_FIELD(cls, "configuration_file")->offset), static_cast<Object*>(newString(programFolder() + programName() + ".config")));
        return made;
    }();
    return setup;
}

Object* loadNamed(const std::string& text, bool raising, Method* asking) {
    AssemblyName name;
    if (!parseAssemblyName(text, name)) raise(makeException("System.IO", "FileLoadException", "The given assembly name or codebase was invalid."));
    if (Assembly* const found = findAssembly(name, asking ? asking->cls->image->assembly : nullptr)) return assemblyObject(found);
    if (raising) raise(makeException("System.IO", "FileNotFoundException", kept("Could not load file or assembly '" + text + "' or one of its dependencies.")));
    return nullptr;
}
Object* loadPath(const std::string& path) {
    std::string why;
    if (!sys::exists(path.c_str())) raise(makeException("System.IO", "FileNotFoundException", kept("Could not load file or assembly '" + path + "' or one of its dependencies.")));
    Assembly* const found = loadAssembly(path.c_str(), &why);
    if (!found) raise("BadImageFormatException", kept(path));
    return assemblyObject(found);
}

// ---- Other application domains
//
// There is one domain in which everything runs. A program that makes another one gets an object of its
// own with its own name; what it has made and called there is made and called here, and shares the
// statics. So a loader of plugins works, and unloading only forgets the name.

struct Made { Object* domain; std::string name; };
std::mutex domainsLock;
std::vector<Made>& madeDomains() { static std::vector<Made> all; return all; }

Object* makeDomain(String* name) {
    Object* const made = permanent(newObject(KNOWN("System", "AppDomain")));
    const std::lock_guard guard(domainsLock);
    madeDomains().push_back({made, text(name)});
    return made;
}
std::string domainName(const Object* of) {
    const std::lock_guard guard(domainsLock);
    for (const Made& one : madeDomains()) if (one.domain == of) return one.name;
    return programName();
}
// Which of them is meant is not told: the class library asks for the number of the one that runs.
void unloadDomain() {
    bool none;
    { const std::lock_guard guard(domainsLock); none = madeDomains().empty(); }
    // Raised without the lock: an exception does not give back what C++ holds.
    if (none) raise(makeException("System", "CannotUnloadAppDomainException", "The default application domain cannot be unloaded."));
}

// There is one context for everybody, unless a thread is told of another.
Object* defaultContext() {
    static Object* const context = [] {
        Class* const cls = KNOWN("System.Runtime.Remoting.Contexts", "Context");
        Object* const made = permanent(newObject(cls));
        made->at<i32>(fieldOf(cls, "domain_id")->offset) = 1;
        return made;
    }();
    return context;
}
Object* contextNow() { Object* const own = self()->context; return own ? own : defaultContext(); }

const Internal system_[] = {
    INTERNAL("System.DateTime::GetSystemTimeAsFileTime", () -> i64 { return i64(sys::clock()); }),
    INTERNAL("System.Threading.Timer::GetTimeMonotonic", () -> i64 { return i64(sys::ticks()); }),
    INTERNAL("System.Diagnostics.Stopwatch::GetTimestamp", () -> i64 { return i64(sys::ticks()); }),
    INTERNAL("System.Environment::get_ExitCode", () -> i32 { return exitCode; }),
    INTERNAL("System.Environment::set_ExitCode", (i32 code) -> void { exitCode = code; }),
    INTERNAL("System.Environment::get_HasShutdownStarted", () -> bool { return shuttingDown; }),
    INTERNAL("System.Environment::GetNewLine", () -> Object* { return newString(sys::WINDOWS ? "\r\n" : "\n"); }),
    INTERNAL("System.Environment::get_Platform", () -> i32 { return sys::WINDOWS ? 2 : 4; }),
    INTERNAL("System.Environment::GetOSVersionString", () -> Object* { return newString(sys::osVersion()); }),
    INTERNAL("System.Environment::get_TickCount", () -> i32 { return i32(sys::ticks() / 10000); }),
    INTERNAL("System.Environment::get_UserName", () -> Object* { return newString(sys::userName()); }),
    INTERNAL("System.Environment::get_MachineName", () -> Object* { return newString(sys::machineName()); }),
    INTERNAL("System.Environment::Exit", (i32 code) -> void { exitCode = code; endProgram(); }),
    INTERNAL("System.Environment::GetCommandLineArgs", () -> Object* {
        Array* const all = newArray(known.string, commandLine().size());
        for (size_t n = 0; n < commandLine().size(); n++) store(&all->items<Object*>()[n], static_cast<Object*>(newString(commandLine()[n])));
        return all;
    }),
    INTERNAL("System.Environment::internalGetEnvironmentVariable_native", (const char* name) -> Object* { std::string value; return sys::variable(name, value) ? newString(value) : nullptr; }),
    INTERNAL("System.Environment::GetEnvironmentVariableNames", () -> Object* {
        const std::vector<std::string> names = sys::variables();
        Array* const all = newArray(known.string, names.size());
        for (size_t n = 0; n < names.size(); n++) store(&all->items<Object*>()[n], static_cast<Object*>(newString(names[n])));
        return all;
    }),
    INTERNAL("System.Environment::InternalSetEnvironmentVariable", (const char16* name, i32 length, const char16* value, i32 size) -> void {
        const std::string text = value ? toUtf8(value, size_t(size)) : "";
        sys::setVariable(toUtf8(name, size_t(length)).c_str(), text.empty() ? nullptr : text.c_str());
    }),
    INTERNAL("System.Environment::InternalSetEnvironmentVariable(string,string)", (String* name, String* value) -> void {
        const std::string said = value ? text(value) : "";
        sys::setVariable(text(name).c_str(), said.empty() ? nullptr : said.c_str());
    }),
    INTERNAL("System.Environment::FailFast", (String* message, Object*, String*) -> void { fatal("the program ends itself: %s", text(message).c_str()); }),
    INTERNAL("System.Environment::GetIs64BitOperatingSystem", () -> bool { return true; }),
    INTERNAL("System.Environment::get_ProcessorCount", () -> i32 { return sys::cores(); }),
    INTERNAL("System.Environment::GetWindowsFolderPath", (i32 folder) -> Object* { return newString(sys::folder(folder)); }),
    INTERNAL("System.Environment::internalBroadcastSettingChange", () -> void {}),
    INTERNAL("System.Environment::internalGetGacPath", () -> Object* { return newString(""); }),
    INTERNAL("System.Environment::internalGetHome", () -> Object* { std::string value; sys::variable(sys::WINDOWS ? "USERPROFILE" : "HOME", value); return newString(value); }),
    INTERNAL("System.Environment::GetLogicalDrivesInternal", () -> Object* {
        const std::vector<std::string> names = sys::drives();
        Array* const all = newArray(known.string, names.size());
        for (size_t n = 0; n < names.size(); n++) store(&all->items<Object*>()[n], static_cast<Object*>(newString(names[n])));
        return all;
    }),
    INTERNAL("System.Environment::GetMachineConfigPath", () -> Object* { return newString(settingsPath()); }),
    INTERNAL("System.Environment::get_bundled_machine_config", () -> Object* { return nullptr; }),
    INTERNAL("System.Environment::GetPageSize", () -> i32 { return 4096; }),
    INTERNAL("Microsoft.Win32.NativeMethods::GetCurrentProcessId", () -> i32 { return sys::processId(); }),
    INTERNAL("System.CLRConfig::CheckThrowUnobservedTaskExceptions", () -> bool { return false; }),
    INTERNAL("System.Runtime.Versioning.VersioningHelper::GetRuntimeId", () -> i32 { return 1; }),
    INTERNAL("System.Runtime.InteropServices.RuntimeInformation::GetRuntimeArchitecture", () -> Object* { return newString(CLR_X86 ? "x86" : sys::WINDOWS ? "x86-64" : "arm64"); }),
    INTERNAL("System.Runtime.InteropServices.RuntimeInformation::GetOSName", () -> Object* { return newString(sys::WINDOWS ? "windows" : "linux"); }),
    INTERNAL("System.Diagnostics.Debugger::IsAttached_internal", () -> bool { return false; }),
    INTERNAL("System.Diagnostics.Debugger::IsLogging", () -> bool { return false; }),
    INTERNAL("System.Diagnostics.Debugger::Log", (i32, String*, String*) -> void {}),
    INTERNAL("System.Diagnostics.Debugger::Log_icall", (i32, String**, String**) -> void {}),
    INTERNAL("Mono.Runtime::mono_runtime_install_handlers", () -> void {}),
    INTERNAL("Mono.Runtime::GetDisplayName", () -> Object* { return newString("6.13.0 (Deviant)"); }),
    INTERNAL("Mono.Runtime::GetNativeStackTrace", (Object*) -> Object* { return newString(""); }),
    INTERNAL("Mono.Runtime::DisableMicrosoftTelemetry", () -> void {}),
    INTERNAL("System.Security.SecurityManager::get_SecurityEnabled", () -> bool { return false; }),
    INTERNAL("System.Security.SecurityManager::set_SecurityEnabled", (bool) -> void {}),
    INTERNAL("System.Security.Policy.Evidence::IsAuthenticodePresent", (Object*) -> bool { return false; }),
    INTERNAL("System.Security.Cryptography.RNGCryptoServiceProvider::RngOpen", () -> bool { return true; }),
    INTERNAL("System.Security.Cryptography.RNGCryptoServiceProvider::RngInitialize", (const u8*, iptr) -> iptr { return 1; }),
    INTERNAL("System.Security.Cryptography.RNGCryptoServiceProvider::RngGetBytes", (iptr handle, u8* out, iptr count) -> iptr { sys::random(out, size_t(count)); return handle; }),
    INTERNAL("System.Security.Cryptography.RNGCryptoServiceProvider::RngInitialize(byte[])", (Array*) -> iptr { return 1; }),
    INTERNAL("System.Security.Cryptography.RNGCryptoServiceProvider::RngGetBytes(intptr,byte[])", (iptr handle, Array* out) -> iptr { sys::random(out->data, out->length); return handle; }),
    INTERNAL("System.Security.Cryptography.RNGCryptoServiceProvider::RngClose", (iptr) -> void {}),
    // 3 is UTF-8. Of Windows the library wants the name, and only when it says so.
    INTERNAL("System.Text.EncodingHelper::InternalCodePage", (i32* page) -> Object* {
        const bool named = *page;
        const u32 usual = sys::codePage();
        *page = usual ? -1 : 3;
        return usual && named ? newString(format("CP%u", usual)) : nullptr;
    }),
    INTERNAL("System.Runtime.Remoting.RemotingServices::IsTransparentProxy", (Object* object) -> bool { return isProxy(object); }),
    INTERNAL("System.Runtime.Remoting.Contexts.Context::RegisterContext", (Object*) -> void {}),
    INTERNAL("System.Runtime.Remoting.Contexts.Context::ReleaseContext", (Object*) -> void {}),
    INTERNAL("System.Runtime.Remoting.Activation.ActivationServices::AllocateUninitializedClassInstance", (Object* type) -> Object* { return newObject(typeFrom(type)->cls); }),
    INTERNAL("System.Runtime.Remoting.Messaging.AsyncResult::Invoke", (Object* result) -> Object* { return runAsync(result); }),

    INTERNAL("System.AppDomain::getSetup", (Object*) -> Object* { return setupOf(); }),
    INTERNAL("System.AppDomain::getFriendlyName", (Object* self) -> Object* { return newString(domainName(self)); }),
    INTERNAL("System.AppDomain::createDomain", (String* name, Object*) -> Object* { if (!name) raiseNull("friendlyName"); return makeDomain(name); }),
    INTERNAL("System.AppDomain::getCurDomain", () -> Object* { return domain; }),
    INTERNAL("System.AppDomain::getRootDomain", () -> Object* { return domain; }),
    INTERNAL("System.AppDomain::InternalSetDomain", (Object* other) -> Object* { return other; }),
    INTERNAL("System.AppDomain::InternalSetDomainByID", (i32) -> Object* { return domain; }),
    INTERNAL("System.AppDomain::InternalPushDomainRef", (Object*) -> void {}),
    INTERNAL("System.AppDomain::InternalPushDomainRefByID", (i32) -> void {}),
    INTERNAL("System.AppDomain::InternalPopDomainRef", () -> void {}),
    INTERNAL("System.AppDomain::InternalSetContext", (Object* context) -> Object* { Object* const before = contextNow(); store(&self()->context, context); return before; }),
    INTERNAL("System.AppDomain::InternalGetContext", () -> Object* { return contextNow(); }),
    INTERNAL("System.AppDomain::InternalGetDefaultContext", () -> Object* { return defaultContext(); }),
    INTERNAL("System.AppDomain::InternalGetProcessGuid", (String* wanted) -> Object* { static String* const guid = static_cast<String*>(permanent(wanted)); return guid; }),
    INTERNAL("System.AppDomain::InternalIsFinalizingForUnload", (i32) -> bool { return false; }),
    INTERNAL("System.AppDomain::InternalUnload", (i32) -> void { unloadDomain(); }),
    INTERNAL("System.AppDomain::ExecuteAssembly", (Object*, Object* assembly, Array* arguments) -> i32 { return runMain(assemblyFrom(assembly), arguments); }),
    INTERNAL("System.AppDomain::GetAssemblies", (Object*, bool) -> Object* {
        std::vector<Assembly*> all;
        { const Guard guard(typeLock); all = assemblies; }
        Array* const array = newArray(KNOWN("System.Reflection", "Assembly"), all.size());
        for (size_t n = 0; n < all.size(); n++) store(&array->items<Object*>()[n], assemblyObject(all[n]));
        return array;
    }),
    INTERNAL("System.AppDomain::GetData", (Object*, String* name) -> Object* {
        if (!name) raiseNull("name");
        const std::string key = text(name);
        if (key == "APPBASE") return newString(programFolder());
        const std::lock_guard guard(dataLock);
        const auto found = domainData().find(key);
        return found == domainData().end() ? nullptr : handleTarget(found->second);
    }),
    INTERNAL("System.AppDomain::SetData", (Object*, String* name, Object* value) -> void {
        if (!name) raiseNull("name");
        const std::string key = text(name);
        const std::lock_guard guard(dataLock);
        u32& handle = domainData()[key];
        if (handle) setHandleTarget(handle, value); else handle = newHandle(value, Hold::Strong);
    }),
    INTERNAL("System.AppDomain::LoadAssembly", (Object*, String* name, Object*, bool, void*) -> Object* { return loadNamed(text(name), true, callerOf(2)); }),
    INTERNAL("System.AppDomain::LoadAssembly(string,System.Security.Policy.Evidence,bool)", (Object*, String* name, Object*, bool) -> Object* { return loadNamed(text(name), true, callerOf(2)); }),
    INTERNAL("System.AppDomain::LoadAssemblyRaw", (Object*, Array* data, Array*, Object*, bool) -> Object* {
        std::string why;
        Image* const image = openImage(data->data, data->length, true, "", &why);
        if (!image) raise("BadImageFormatException", kept(why));
        Assembly* const assembly = loadAssembly(image);
        if (!assembly) raise("BadImageFormatException");
        return assemblyObject(assembly);
    }),
    INTERNAL("System.AppDomain::DoUnhandledException", (Object*, Object* exception) -> void { note("an exception nobody took: %s", nameOf(exception->cls()).c_str()); }),
    INTERNAL("System.Reflection.Assembly::LoadFrom", (String* path, bool, void*) -> Object* { if (!path) raiseNull("assemblyFile"); return loadPath(text(path)); }),
    INTERNAL("System.Reflection.Assembly::LoadFrom(string,bool)", (String* path, bool) -> Object* { if (!path) raiseNull("assemblyFile"); return loadPath(text(path)); }),
    INTERNAL("System.Reflection.Assembly::LoadFile_internal", (String* path, void*) -> Object* { if (!path) raiseNull("assemblyFile"); return loadPath(text(path)); }),
    INTERNAL("System.Reflection.Assembly::load_with_partial_name", (String* name, Object*) -> Object* { return loadNamed(text(name), false, callerOf(1)); }),
    INTERNAL("System.Reflection.Assembly::GetEntryAssembly", () -> Object* { return entryAssembly ? assemblyObject(entryAssembly) : nullptr; }),
    INTERNAL("System.Reflection.Assembly::GetExecutingAssembly", () -> Object* { Method* const by = callerOf(0); return by ? assemblyObject(by->cls->image->assembly) : nullptr; }),
    INTERNAL("System.Reflection.Assembly::GetCallingAssembly", () -> Object* { Method* by = callerOf(1); if (!by) by = callerOf(0); return by ? assemblyObject(by->cls->image->assembly) : nullptr; }),
};

} // namespace

void setCommandLine(const std::vector<std::string>& all) { commandLine() = all; }

void addCoreInternals() {
    addInternals(arrays, std::size(arrays));
    addInternals(values, std::size(values));
    addInternals(memory, std::size(memory));
    addInternals(system_, std::size(system_));
}

} // namespace clr
