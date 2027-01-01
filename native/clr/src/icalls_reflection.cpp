// Questions a program asks about types and their members.
#include <strings.h>

#include <algorithm>

#include "code.h"
#include "helpers.h"
#include "icalls.h"
#include "marshal.h"
#include "reflection.h"

namespace clr {

namespace {

enum Binding : u32 { IGNORE_CASE = 1, DECLARED_ONLY = 2, INSTANCE = 4, STATIC = 8, PUBLIC = 16, NON_PUBLIC = 32, FLATTEN = 64 };
enum Listing : u32 { ALL, BY_NAME, BY_NAME_ANY_CASE, BY_HANDLE };

struct Names {
    const char* name;
    bool anyCase;
    Names(const char* wanted, u32 flags, u32 listing) : name(listing == ALL ? nullptr : wanted), anyCase((flags & IGNORE_CASE) || listing == BY_NAME_ANY_CASE) {}
    bool fits(const char* other) const { return !name || !(anyCase ? strcasecmp(name, other) : strcmp(name, other)); }
};
bool seen(u32 access, bool isStatic, bool own, u32 flags) {
    if (access == 6 ? !(flags & PUBLIC) : !(flags & NON_PUBLIC) || (access == 1 && !own)) return false;
    return isStatic ? (flags & STATIC) && (own || (flags & FLATTEN)) : (flags & INSTANCE) != 0;
}
u32 accessOf(const Method* method) { return method->flags & flag::ACCESS_MASK; }

Array* typeArray(const std::vector<Type*>& all, Class* of = nullptr) {
    Array* const array = newArray(of ? of : known.type, all.size());
    for (size_t n = 0; n < all.size(); n++) store(&array->items<Object*>()[n], typeObject(all[n]));
    return array;
}
std::vector<Type*> typesFrom(Array* array) {
    std::vector<Type*> all;
    for (u64 n = 0; n < array->length; n++) {
        if (!array->items<Object*>()[n]) raiseNull("typeArguments");
        all.push_back(typeFrom(array->items<Object*>()[n]));
    }
    return all;
}
Class* open(Class* cls) { return cls->definition ? cls->definition : cls; }

// The number that stands at a type as text. The first three groups are numbers of their own, whose
// bytes lie the other way around.
u32 listingOf(const char* name, bool anyCase) { return !name ? ALL : anyCase ? BY_NAME_ANY_CASE : BY_NAME; }
void guidOf(Object* type, Array* out) {
    const Class* const cls = open(typeFrom(type)->cls);
    memset(out->data, 0, 16);
    u32 first = 0, last = 0;
    if (cls->token) attributesOf(cls->image, cls->token, first, last);
    for (u32 row = first; row < last; row++) {
        const Class* const attribute = attributeClass(cls->image, row);
        if (!attribute || !same(attribute->name, "GuidAttribute")) continue;
        const Blob blob = cls->image->blob(CUSTOM_ATTRIBUTE, row, column::ATTRIBUTE_VALUE);
        if (blob.size < 3 + 36 || blob.data[2] != 36) return;
        const char* const text = reinterpret_cast<const char*>(blob.data) + 3;
        const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0; };
        constexpr u8 PLACES[16] = {6, 4, 2, 0, 11, 9, 16, 14, 19, 21, 24, 26, 28, 30, 32, 34};
        for (int n = 0; n < 16; n++) out->data[n] = u8(digit(text[PLACES[n]]) << 4 | digit(text[PLACES[n] + 1]));
        return;
    }
    // One without a number gets one that is worked out from its members, for the sake of COM alone.
    if (cls->isInterface()) help::raiseAbsent("System.RuntimeType:GetGUID of an interface without a number of its own");
}

void* methodsOf(Object* type, const char* name, u32 flags, u32 listing) {
    Type* const of = typeFrom(type);
    std::vector<void*> all;
    if (of->byref) return newList(all);
    const Names names(name, flags, listing);
    std::vector<bool> taken;
    for (Class* cls = of->cls; cls; cls = cls->parent) {
        if (!needTable(cls)) raiseMissing();
        for (Method* const method : cls->methods) {
            if (method->slot >= 0 && !cls->isInterface()) {
                // One that another in a class below has taken the place of is not told again.
                if (size_t(method->slot) >= taken.size()) taken.resize(size_t(method->slot) + 1);
                if (taken[size_t(method->slot)]) continue;
                if (!(method->flags & flag::NEW_SLOT)) taken[size_t(method->slot)] = true;
            }
            if (method->isCtor() || method->isCctor()) continue;
            if (seen(accessOf(method), method->isStatic(), cls == of->cls, flags) && names.fits(method->name)) all.push_back(method);
        }
        if (flags & DECLARED_ONLY) break;
    }
    return newList(all);
}
void* constructorsOf(Object* type, u32 flags) {
    Type* const of = typeFrom(type);
    std::vector<void*> all;
    if (of->byref) return newList(all);
    if (!needMethods(of->cls)) raiseMissing();
    for (Method* const method : of->cls->methods) if ((method->isCtor() || method->isCctor()) && seen(accessOf(method), method->isStatic(), true, flags)) all.push_back(method);
    return newList(all);
}
void* fieldsOf(Object* type, const char* name, u32 flags, u32 listing) {
    Type* const of = typeFrom(type);
    std::vector<void*> all;
    if (of->byref) return newList(all);
    const Names names(name, flags, listing);
    for (Class* cls = of->cls; cls; cls = cls->parent) {
        if (!needFields(cls)) raiseMissing();
        for (Field& field : cls->fields) if (seen(field.flags & 7, field.isStatic(), cls == of->cls, flags) && names.fits(field.name)) all.push_back(&field);
        if (flags & DECLARED_ONLY) break;
    }
    return newList(all);
}
bool sameAccessor(Method* a, Method* b) { return (a->slot >= 0 && a->slot == b->slot) || sameSignature((a->definition ? a->definition : a)->signature(), (b->definition ? b->definition : b)->signature()); }
void* propertiesOf(Object* type, const char* name, u32 flags, u32 listing) {
    Type* const of = typeFrom(type);
    std::vector<void*> all;
    if (of->byref) return newList(all);
    const Names names(name, listing == BY_NAME ? 0 : flags, listing);
    for (Class* cls = of->cls; cls; cls = cls->parent) {
        if (!needTable(cls)) raiseMissing();
        needProperties(cls);
        for (Property& property : cls->properties) {
            const Method* const either = property.get ? property.get : property.set;
            if (!either) continue;
            const bool open = (property.get && accessOf(property.get) == 6) || (property.set && accessOf(property.set) == 6), own = cls == of->cls;
            const u32 access = open ? 6 : (property.get && accessOf(property.get) != 1) || (property.set && accessOf(property.set) != 1) ? 4 : 1;
            if (!seen(access, either->isStatic(), own, flags) || !names.fits(property.name)) continue;
            bool hidden = false;
            for (void* const one : all) {
                const auto* const other = static_cast<const Property*>(one);
                hidden |= same(other->name, property.name) && !(other->get && property.get && !sameAccessor(other->get, property.get)) && !(other->set && property.set && !sameAccessor(other->set, property.set));
            }
            if (!hidden) all.push_back(&property);
        }
        if (flags & DECLARED_ONLY) break;
    }
    return newList(all);
}
void* eventsOf(Object* type, const char* name, u32 listing) {
    Type* const of = typeFrom(type);
    std::vector<void*> all;
    if (of->byref) return newList(all);
    const Names names(name, 0, listing);
    for (Class* cls = of->cls; cls; cls = cls->parent) {
        if (!needMethods(cls)) raiseMissing();
        needEvents(cls);
        for (Event& event : cls->events) {
            const Method* const any = event.add ? event.add : event.remove ? event.remove : event.raise;
            if (cls != of->cls && (!any || accessOf(any) == 1)) continue;
            bool hidden = !names.fits(event.name);
            for (void* const one : all) hidden |= same(static_cast<const Event*>(one)->name, event.name);
            if (!hidden) all.push_back(&event);
        }
    }
    return newList(all);
}
void* nestedOf(Object* type, const char* name, u32 flags, u32 listing) {
    Type* const of = typeFrom(type);
    std::vector<void*> all;
    const Class* const outer = open(of->cls);
    if (of->byref || !outer->token || outer->token >> 24 != TYPE_DEF) return newList(all);
    const Names names(name, flags, listing);
    Image* const image = outer->image;
    for (u32 row = 1; row < image->nestedIn.size(); row++) {
        if (image->nestedIn[row] != (outer->token & 0xFFFFFF)) continue;
        Class* const cls = classFromDefinition(image, row);
        if (!cls) continue;
        if ((cls->flags & 7) == 2 ? !(flags & PUBLIC) : !(flags & NON_PUBLIC)) continue;
        if (names.fits(cls->name)) all.push_back(&cls->type);
    }
    return newList(all);
}

i32 typeCode(const Type* type) {
    if (type->byref) return 1;
    const Class* const cls = type->cls;
    switch (cls->storage()) {
        case El::Void: return 1;
        case El::Bool: return 3;
        case El::Char: return 4;
        case El::I1: return 5;
        case El::U1: return 6;
        case El::I2: return 7;
        case El::U2: return 8;
        case El::I4: return 9;
        case El::U4: return 10;
        case El::I8: return 11;
        case El::U8: return 12;
        case El::R4: return 13;
        case El::R8: return 14;
        case El::String: return 18;
        default: break;
    }
    if (cls->image == known.corlib->image && same(cls->space, "System")) {
        if (same(cls->name, "Decimal")) return 15;
        if (same(cls->name, "DateTime")) return 16;
        if (same(cls->name, "DBNull")) return 2;
    }
    return 1;
}

Object* createInstance(Object* type) {
    Class* const cls = typeFrom(type)->cls;
    if (cls->nullable) return nullptr;
    if (containsOpen(&cls->type)) raise("ArgumentException", kept("Cannot create an instance of " + nameOf(cls) + " because Type.ContainsGenericParameters is true."));
    if (cls->isInterface() || (cls->flags & flag::ABSTRACT_TYPE)) raise("MissingMethodException", kept("Cannot create an abstract class '" + nameOf(cls) + "'."));
    Method* const make = constructorOf(cls, {});
    if (!make && !cls->valueType) raise("MissingMethodException", kept("Default constructor not found for type " + nameOf(cls)));
    Object* const object = newObject(cls);
    Object* thrown = nullptr;
    if (make) invoke(make, cls->valueType ? object->value() : object, nullptr, &thrown);
    if (thrown) raise(thrown);
    return object;
}

void interfaceMap(Object* type, Object* interface, Object** targets, Object** methods) {
    Class *const cls = typeFrom(type)->cls, *const of = typeFrom(interface)->cls;
    if (!needTable(cls) || !needTable(of)) raiseMissing();
    std::vector<Method*> declared;
    for (Method* const method : of->methods) if (method->isVirtual()) declared.push_back(method);
    Class* const info = KNOWN("System.Reflection", "MethodInfo");
    Array* const from = newArray(info, declared.size());
    store(methods, static_cast<Object*>(from));
    Array* const to = newArray(info, declared.size());
    store(targets, static_cast<Object*>(to));
    for (size_t n = 0; n < declared.size(); n++) {
        store(&from->items<Object*>()[n], methodObject(declared[n]));
        if (Method* const target = virtualTarget(cls, declared[n])) store(&to->items<Object*>()[n], methodObject(target));
    }
}

struct ParameterInfo { Class* cls; const char* name; u16 flags; u32 token; Class** constraints; };
ParameterInfo* parameterInfo(Object* type) {
    Class* const cls = typeFrom(type)->cls;
    const Guard guard(typeLock);
    if (cls->extra) return static_cast<ParameterInfo*>(cls->extra);
    // The constraints are read when something first asks what is in the type, and nothing may have so far.
    needFields(cls);
    auto* const info = typeArena.make<ParameterInfo>();
    *info = {cls, cls->name, cls->constraintFlags, cls->token, typeArena.array<Class*>(cls->constraints.count + 1)};
    for (u32 n = 0; n < cls->constraints.count; n++) info->constraints[n] = cls->constraints[n];
    cls->extra = info;
    return info;
}

Method* instantiatedLike(Object* type, Method* method) {
    Class* const cls = typeFrom(type)->cls;
    Method* const found = cls->definition ? methodIn(cls, method->definition && !method->arguments ? method->definition : method) : method;
    if (!found) raiseMissing();
    return found;
}

// The compiler gives such a type an attribute.
bool livesOnStack(Class* cls) {
    cls = open(cls);
    if (!cls->valueType || cls->token >> 24 != TYPE_DEF) return false;
    u32 first, last;
    attributesOf(cls->image, cls->token, first, last);
    for (u32 row = first; row < last; row++) {
        const Class* const attribute = attributeClass(cls->image, row);
        if (attribute && same(attribute->name, "IsByRefLikeAttribute")) return true;
    }
    return false;
}

Object* typeNamed(String* name, bool throws, bool ignoreCase) {
    Assembly* from = nullptr;
    eachFrame([&](const Frame& frame) { if (frame.method->cls->image == known.corlib->image) return true; from = frame.method->cls->image->assembly; return false; });
    const std::string wanted = text(name);
    Type* const type = typeByName(wanted, from, ignoreCase);
    if (!type && throws) raise("TypeLoadException", kept("Could not load type '" + wanted + "'."));
    return type ? typeObject(type) : nullptr;
}

const Internal types[] = {
    INTERNAL("System.Type::internal_from_handle", (Type* type) -> Object* { return type ? typeObject(type) : nullptr; }),
    INTERNAL("System.RuntimeType::IsWindowsRuntimeObjectType", (Object*) -> bool { return false; }),
    INTERNAL("System.RuntimeType::IsTypeExportedToWindowsRuntime", (Object*) -> bool { return false; }),
    INTERNAL("System.RuntimeType::GetCorrespondingInflatedMethod", (Object* type, Object* method) -> Object* { return methodObject(instantiatedLike(type, methodFrom(method)), typeFrom(type)->cls); }),
    INTERNAL("System.RuntimeType::GetCorrespondingInflatedConstructor", (Object* type, Object* method) -> Object* { return methodObject(instantiatedLike(type, methodFrom(method)), typeFrom(type)->cls); }),
    INTERNAL("System.RuntimeType::make_array_type", (Object* type, i32 rank) -> Object* {
        Type* const of = typeFrom(type);
        if (of->byref || of->el == El::Void) raise("TypeLoadException", kept("Could not create array type of '" + nameOf(of) + "'."));
        return typeObject(&(rank ? arrayOf(of->cls, u32(rank)) : arrayOf(of->cls))->type);
    }),
    INTERNAL("System.RuntimeType::make_byref_type", (Object* type) -> Object* { Type* const of = typeFrom(type); if (of->byref) raise("TypeLoadException", "Can not create a byref type from another one."); return typeObject(&of->cls->byref); }),
    INTERNAL("System.RuntimeType::MakePointerType", (Object* type) -> Object* { Type* const of = typeFrom(type); if (of->byref) raise("TypeLoadException", "Can not create a pointer to a byref type."); return typeObject(&pointerTo(of)->type); }),
    INTERNAL("System.RuntimeType::MakeGenericType", (Object* type, Array* arguments) -> Object* {
        Class* const made = instantiate(open(typeFrom(type)->cls), typesFrom(arguments));
        if (!made) raiseMissing();
        return typeObject(&made->type);
    }),
    INTERNAL("System.RuntimeType::GetMethodsByName_native", (Object* type, const char* name, u32 flags, u32 listing) -> void* { return methodsOf(type, name, flags, listing); }),
    INTERNAL("System.RuntimeType::GetPropertiesByName_native", (Object* type, const char* name, u32 flags, u32 listing) -> void* { return propertiesOf(type, name, flags, listing); }),
    INTERNAL("System.RuntimeType::GetConstructors_native", (Object* type, u32 flags) -> void* { return constructorsOf(type, flags); }),
    INTERNAL("System.RuntimeType::GetEvents_native", (Object* type, const char* name, u32 listing) -> void* { return eventsOf(type, name, listing); }),
    INTERNAL("System.RuntimeType::GetFields_native", (Object* type, const char* name, u32 flags, u32 listing) -> void* { return fieldsOf(type, name, flags, listing); }),
    INTERNAL("System.RuntimeType::GetNestedTypes_native", (Object* type, const char* name, u32 flags, u32 listing) -> void* { return nestedOf(type, name, flags, listing); }),
    // Older class libraries only say whether the case counts; without a name all of them are meant.
    INTERNAL("System.RuntimeType::GetMethodsByName_native(intptr,System.Reflection.BindingFlags,bool)", (Object* type, const char* name, u32 flags, bool anyCase) -> void* { return methodsOf(type, name, flags, listingOf(name, anyCase)); }),
    INTERNAL("System.RuntimeType::GetPropertiesByName_native(intptr,System.Reflection.BindingFlags,bool)", (Object* type, const char* name, u32 flags, bool anyCase) -> void* { return propertiesOf(type, name, flags, listingOf(name, anyCase)); }),
    INTERNAL("System.RuntimeType::GetEvents_native(intptr,System.Reflection.BindingFlags)", (Object* type, const char* name, u32 flags) -> void* { return eventsOf(type, name, listingOf(name, flags & IGNORE_CASE)); }),
    INTERNAL("System.RuntimeType::GetFields_native(intptr,System.Reflection.BindingFlags)", (Object* type, const char* name, u32 flags) -> void* { return fieldsOf(type, name, flags, listingOf(name, flags & IGNORE_CASE)); }),
    INTERNAL("System.RuntimeType::GetNestedTypes_native(intptr,System.Reflection.BindingFlags)", (Object* type, const char* name, u32 flags) -> void* { return nestedOf(type, name, flags, listingOf(name, flags & IGNORE_CASE)); }),
    INTERNAL("System.RuntimeTypeHandle::IsArray", (Object* type) -> bool { const Type* const of = typeFrom(type); return !of->byref && of->cls->isArray(); }),
    INTERNAL("System.RuntimeTypeHandle::IsByRef", (Object* type) -> bool { return typeFrom(type)->byref; }),
    INTERNAL("System.RuntimeTypeHandle::IsPointer", (Object* type) -> bool { const Type* const of = typeFrom(type); return !of->byref && of->cls->type.el == El::Ptr; }),
    INTERNAL("System.RuntimeTypeHandle::IsPrimitive", (Object* type) -> bool { const Type* const of = typeFrom(type); const El el = of->cls->type.el; return !of->byref && ((el >= El::Bool && el <= El::R8) || el == El::I || el == El::U); }),
    INTERNAL("System.Type::internal_from_name", (String* name, bool throws, bool ignoreCase) -> Object* { return typeNamed(name, throws, ignoreCase); }),
    INTERNAL("System.RuntimeType::GetInterfaceMapData", (Object* type, Object* interface, Object** targets, Object** methods) -> void { interfaceMap(type, interface, targets, methods); }),
    INTERNAL("System.RuntimeType::GetGUID", (Object* type, Array* out) -> void { guidOf(type, out); }),
    INTERNAL("System.RuntimeType::GetPacking", (Object* type, i32* packing, i32* size) -> void {
        const Class* const cls = open(typeFrom(type)->cls);
        const u32 row = cls->image->find(CLASS_LAYOUT, column::LAYOUT_PARENT, cls->token & 0xFFFFFF);
        *packing = row ? i32(cls->image->get(CLASS_LAYOUT, row, column::LAYOUT_PACKING)) : 8;
        *size = row ? i32(cls->image->get(CLASS_LAYOUT, row, column::LAYOUT_SIZE)) : 0;
    }),
    INTERNAL("System.RuntimeType::GetTypeCodeImplInternal", (Object* type) -> i32 { return typeCode(typeFrom(type)); }),
    INTERNAL("System.RuntimeType::CreateInstanceInternal", (Object* type) -> Object* { return createInstance(type); }),
    INTERNAL("System.RuntimeType::get_DeclaringMethod", (Object* type) -> Object* { const Type* const of = typeFrom(type); return !of->byref && of->el == El::MVar && of->cls->ofMethod ? methodObject(of->cls->ofMethod) : nullptr; }),
    INTERNAL("System.RuntimeType::getFullName", (Object* type, bool full, bool qualified) -> Object* {
        const Type* const of = typeFrom(type);
        if (full && (of->el == El::Var || of->el == El::MVar)) return nullptr;
        return newString(typeName(of, !full ? Naming::Reflection : qualified ? Naming::Qualified : Naming::Full));
    }),
    INTERNAL("System.RuntimeType::GetGenericArgumentsInternal", (Object* type, bool exact) -> Object* {
        const Class* const cls = typeFrom(type)->cls;
        return typeArray({cls->arguments.begin(), cls->arguments.end()}, exact ? known.runtimeType : nullptr);
    }),
    INTERNAL("System.RuntimeType::GetGenericParameterPosition", (Object* type) -> i32 { const Type* const of = typeFrom(type); return of->el == El::Var || of->el == El::MVar ? i32(of->cls->number) : -1; }),
    INTERNAL("System.RuntimeType::GetInterfaces", (Object* type) -> Object* {
        Class* const cls = typeFrom(type)->cls;
        if (!needTable(cls)) raiseMissing();
        std::vector<Type*> all;
        for (Class* const one : cls->interfaces) all.push_back(&one->type);
        return typeArray(all);
    }),
    INTERNAL("System.RuntimeType::get_DeclaringType", (Object* type) -> Object* {
        const Type* const of = typeFrom(type);
        const Class* const cls = open(of->cls);
        if (of->byref) return nullptr;
        if (cls->type.el == El::Var) return cls->outer ? typeObject(&cls->outer->type) : nullptr;
        if (cls->type.el == El::MVar) return cls->ofMethod ? typeObject(&cls->ofMethod->cls->type) : nullptr;
        return cls->outer && !cls->isArray() && cls->type.el != El::Ptr ? typeObject(&cls->outer->type) : nullptr;
    }),
    INTERNAL("System.RuntimeType::get_Name", (Object* type) -> Object* {
        const Type* const of = typeFrom(type);
        std::string end;
        const Class* cls = of->cls;
        for (; cls->isArray() || cls->type.el == El::Ptr; cls = cls->element) end = (cls->type.el == El::Ptr ? "*" : cls->type.el == El::SzArray ? "[]" : "[" + (cls->rank == 1 ? "*" : std::string(size_t(cls->rank - 1), ',')) + "]") + end;
        return newString(cls->name + end + (of->byref ? "&" : ""));
    }),
    INTERNAL("System.RuntimeType::get_Namespace", (Object* type) -> Object* {
        const Class* cls = typeFrom(type)->cls;
        while (cls->isArray() || cls->type.el == El::Ptr) cls = cls->element;
        if (cls->type.el == El::MVar && cls->ofMethod) cls = cls->ofMethod->cls;
        for (cls = open(const_cast<Class*>(cls)); cls->outer; cls = open(cls->outer)) {}
        return *cls->space ? newString(cls->space) : nullptr;
    }),
    INTERNAL("System.RuntimeType::get_core_clr_security_level", (Object*) -> i32 { return 0; }),

    INTERNAL("System.RuntimeTypeHandle::GetAttributes", (Object* type) -> u32 { return typeFrom(type)->cls->flags; }),
    INTERNAL("System.RuntimeTypeHandle::GetMetadataToken", (Object* type) -> u32 { return open(typeFrom(type)->cls)->token; }),
    INTERNAL("System.RuntimeTypeHandle::GetGenericTypeDefinition_impl", (Object* type) -> Object* { Class* const cls = typeFrom(type)->cls; return cls->arguments ? typeObject(&open(cls)->type) : nullptr; }),
    INTERNAL("System.RuntimeTypeHandle::GetCorElementType", (Object* type) -> i32 { const Type* const of = typeFrom(type); return of->byref ? int(El::ByRef) : of->cls->definition ? int(El::Inst) : of->cls == known.object ? int(El::Object) : int(of->el); }),
    INTERNAL("System.RuntimeTypeHandle::HasInstantiation", (Object* type) -> bool { const Type* const of = typeFrom(type); return !of->byref && of->cls->arguments; }),
    INTERNAL("System.RuntimeTypeHandle::IsComObject", (Object*) -> bool { return false; }),
    INTERNAL("System.RuntimeTypeHandle::IsInstanceOfType", (Object* type, Object* object) -> bool { Class* const cls = typeFrom(type)->cls; needTable(cls); return isInstance(object, cls) != nullptr; }),
    INTERNAL("System.RuntimeTypeHandle::HasReferences", (Object* type) -> bool { Class* const cls = typeFrom(type)->cls; needLayout(cls); return cls->hasPointers; }),
    INTERNAL("System.RuntimeTypeHandle::GetArrayRank", (Object* type) -> i32 {
        const Class* const cls = typeFrom(type)->cls;
        if (!cls->isArray()) raise("ArgumentException", "Type must be an array type.");
        return cls->type.el == El::SzArray ? 1 : cls->rank;
    }),
    INTERNAL("System.RuntimeTypeHandle::GetAssembly", (Object* type) -> Object* { return assemblyObject(typeFrom(type)->cls->image->assembly); }),
    INTERNAL("System.RuntimeTypeHandle::GetModule", (Object* type) -> Object* { return moduleObject(typeFrom(type)->cls->image->assembly); }),
    INTERNAL("System.RuntimeTypeHandle::GetElementType", (Object* type) -> Object* {
        const Type* const of = typeFrom(type);
        if (of->byref) return typeObject(&of->cls->type);
        return of->cls->isArray() || of->cls->type.el == El::Ptr ? typeObject(&of->cls->element->type) : nullptr;
    }),
    INTERNAL("System.RuntimeTypeHandle::IsGenericVariable", (Object* type) -> bool { const Type* const of = typeFrom(type); return !of->byref && (of->el == El::Var || of->el == El::MVar); }),
    INTERNAL("System.RuntimeTypeHandle::GetBaseType", (Object* type) -> Object* { const Type* const of = typeFrom(type); return !of->byref && of->cls->parent ? typeObject(&of->cls->parent->type) : nullptr; }),
    INTERNAL("System.RuntimeTypeHandle::type_is_assignable_from", (Object* type, Object* other) -> bool {
        const Type *const to = typeFrom(type), *const from = typeFrom(other);
        if (to->byref != from->byref) return false;
        needTable(from->cls);
        needTable(to->cls);
        if (to->byref) return from->cls == to->cls;
        return from->cls == to->cls || assignable(from->cls, to->cls);
    }),
    INTERNAL("System.RuntimeTypeHandle::IsGenericTypeDefinition", (Object* type) -> bool { const Type* const of = typeFrom(type); return !of->byref && of->cls->isGenericDefinition(); }),
    INTERNAL("System.RuntimeTypeHandle::GetGenericParameterInfo", (Object* type) -> void* { return parameterInfo(type); }),
    INTERNAL("System.RuntimeTypeHandle::is_subclass_of", (Type* child, Type* parent) -> bool { needTable(child->cls); needTable(parent->cls); return child->cls != parent->cls && !parent->cls->isInterface() && subclassOf(child->cls, parent->cls); }),
    INTERNAL("System.RuntimeTypeHandle::IsByRefLike", (Object* type) -> bool { const Type* const of = typeFrom(type); return !of->byref && livesOnStack(of->cls); }),
    INTERNAL("System.RuntimeTypeHandle::internal_from_name", (String* name, void*, Object*, bool throws, bool ignoreCase, bool) -> Object* { return typeNamed(name, throws, ignoreCase); }),
};

// ---- Methods

struct MethodInfo { Object *parent, *ret; u32 flags, impl, convention; };
struct PropertyInfo { Object *parent, *declaring, *name, *get, *set; u32 flags; };
struct EventInfo { Object *declaring, *reflected, *name, *add, *remove, *raise; u32 flags; Object* others; };

Object* invokeFrom(Object* info, Object* self, Array* arguments, Object** thrown) {
    Method* method = methodFrom(info);
    *thrown = nullptr;
    Class* const cls = method->cls;
    const Sig* const sig = method->signature();
    const auto refuse = [&](Class* exception, const char* message) { store(thrown, makeException(exception, message)); return static_cast<Object*>(nullptr); };
    if ((arguments ? arguments->length : 0) != sig->params.count) return refuse(KNOWN("System.Reflection", "TargetParameterCountException"), "Number of parameters specified does not match the expected number.");
    if (containsOpen(&cls->type) || method->isGenericDefinition()) return refuse(KNOWN("System", "InvalidOperationException"), "Late bound operations cannot be performed on types or methods for which ContainsGenericParameters is true.");
    void* target = nullptr;
    Object* made = nullptr;
    if (!method->isStatic()) {
        if (method->isCtor() && !self) {
            if (cls->flags & flag::ABSTRACT_TYPE) return refuse(KNOWN("System", "MemberAccessException"), kept("Cannot create an instance of " + nameOf(cls) + " because it is an abstract class."));
            if (cls->isArray()) {
                Array* const all = arguments;
                std::vector<i32> numbers;
                for (u64 n = 0; n < all->length; n++) numbers.push_back(*static_cast<i32*>(all->items<Object*>()[n]->value()));
                return help::makeRanked(cls, numbers.data(), u32(numbers.size()));
            }
            if (cls == known.string) {
                for (Method* const other : (needMethods(cls), cls->methods)) if ((same(other->name, "Ctor") || same(other->name, "CreateString")) && other->signature()->params.count == sig->params.count) {
                    bool alike = true;
                    for (u32 n = 0; n < sig->params.count; n++) alike &= sameType(sig->params[n], other->signature()->params[n]);
                    if (alike) return invokeBoxed(other, nullptr, arguments, thrown);
                }
                return nullptr;
            }
            made = self = newObject(cls);
        } else {
            if (!self) return refuse(KNOWN("System.Reflection", "TargetException"), "Non-static method requires a target.");
            if (!isInstance(self, cls)) return refuse(KNOWN("System.Reflection", "TargetException"), "Object does not match target type.");
            if (method->isVirtual()) if (Method* const found = virtualTarget(self->cls(), method)) method = found;
        }
        target = method->cls->valueType ? self->value() : self;
    }
    if (method->isAbstract()) return refuse(KNOWN("System", "MethodAccessException"), "Cannot invoke an abstract method.");
    Object* failure = nullptr;
    Object* const result = invokeBoxed(method, target, arguments, &failure);
    // What the method itself throws goes on from here, and the library puts it into another one.
    if (failure) raise(failure);
    return made ? made : result;
}

Object* bodyOf(Method* method) {
    Body body;
    Method* const from = method->definition ? method->definition : method;
    if (method->isAbstract() || method->isInternal() || method->isPInvoke() || !from->rva || !from->cls->image->body(from->rva, body)) return nullptr;
    Class* const cls = KNOWN("System.Reflection", "MethodBody");
    // Older class libraries have no classes of their own for these two.
    Class* clauseClass = KNOWN("System.Reflection", "RuntimeExceptionHandlingClause");
    Class* localClass = KNOWN("System.Reflection", "RuntimeLocalVariableInfo");
    if (!clauseClass) clauseClass = KNOWN("System.Reflection", "ExceptionHandlingClause");
    if (!localClass) localClass = KNOWN("System.Reflection", "LocalVariableInfo");
    if (!clauseClass || !localClass) raise("NotSupportedException");
    Object* const object = newObject(cls);
    const auto put = [](Object* to, const char* field, Object* value) { store(&to->at<Object*>(fieldOf(to->cls(), field)->offset), value); };
    Array* const il = newArray(known.u1, body.size);
    memcpy(il->data, body.code, body.size);
    put(object, "il", il);
    object->at<bool>(fieldOf(cls, "init_locals")->offset) = body.initLocals;
    object->at<u32>(fieldOf(cls, "max_stack")->offset) = body.maxStack;
    object->at<u32>(fieldOf(cls, "sig_token")->offset) = body.locals;
    Array* const clauses = newArray(KNOWN("System.Reflection", "ExceptionHandlingClause"), body.clauses.size());
    put(object, "clauses", clauses);
    for (size_t n = 0; n < body.clauses.size(); n++) {
        const Clause& clause = body.clauses[n];
        Object* const one = newObject(clauseClass);
        store(&clauses->items<Object*>()[n], one);
        const auto set = [&](const char* field, u32 value) { one->at<u32>(fieldOf(clauseClass, field)->offset) = value; };
        set("flags", clause.kind);
        set("try_offset", clause.tryStart);
        set("try_length", clause.tryEnd - clause.tryStart);
        set("handler_offset", clause.handlerStart);
        set("handler_length", clause.handlerEnd - clause.handlerStart);
        if (clause.kind == CLAUSE_FILTER) set("filter_offset", clause.filterOrToken);
        if (clause.kind == CLAUSE_CATCH) if (Class* const type = classFromToken(from->cls->image, clause.filterOrToken, contextOf(method))) put(one, "catch_type", typeObject(&type->type));
    }
    std::vector<std::pair<Type*, bool>> locals;
    if (body.locals) {
        const Blob blob = from->cls->image->blob(STAND_ALONE_SIG, body.locals & 0xFFFFFF, 0);
        Reader reader{blob.data, blob.data + blob.size};
        const Guard guard(typeLock);
        if (reader.byte() == 7) for (u32 count = reader.number(); count; count--) { const bool pinned = reader.peek() == u8(El::Pinned); Type* const type = readType(from->cls->image, reader, contextOf(method)); if (type) locals.push_back({type, pinned}); }
    }
    Array* const variables = newArray(KNOWN("System.Reflection", "LocalVariableInfo"), locals.size());
    put(object, "locals", variables);
    for (size_t n = 0; n < locals.size(); n++) {
        Object* const one = newObject(localClass);
        store(&variables->items<Object*>()[n], one);
        put(one, "type", typeObject(locals[n].first));
        one->at<bool>(fieldOf(localClass, "is_pinned")->offset) = locals[n].second;
        one->at<u16>(fieldOf(localClass, "position")->offset) = u16(n);
    }
    return object;
}

Method* baseOf(Method* method, bool first) {
    if (!method->isVirtual() || (method->flags & flag::NEW_SLOT) || method->slot < 0) return method;
    Method* found = method;
    for (Class* cls = method->cls->parent; cls; cls = cls->parent) {
        if (!needTable(cls) || u32(method->slot) >= cls->slots.count) break;
        Method* const other = cls->slots[u32(method->slot)];
        if (!other) break;
        found = other;
        if (!first) break;
    }
    return found;
}

const Internal methods[] = {
    INTERNAL("System.Reflection.MethodBase::GetCurrentMethod", () -> Object* { Method* const by = callerOf(0); return by ? methodObject(by) : nullptr; }),
    INTERNAL("System.Reflection.MonoMethodInfo::get_method_info", (Method* method, MethodInfo* out) -> void {
        const Sig* const sig = method->signature();
        if (sig->convention == 0xFF) raiseMissing();
        store(&out->parent, typeObject(&method->cls->type));
        store(&out->ret, typeObject(sig->ret));
        out->flags = method->flags;
        out->impl = method->impl;
        out->convention = (sig->varargs ? 2 : 1) | (sig->hasThis ? 0x20 : 0) | (sig->explicitThis ? 0x40 : 0);
    }),
    INTERNAL("System.Reflection.MonoMethodInfo::get_method_attributes", (Method* method) -> u32 { return method->flags; }),
    INTERNAL("System.Reflection.MonoMethodInfo::get_parameter_info", (Method* method, Object* member) -> Object* { return parameterObjects(method, member); }),
    INTERNAL("System.Reflection.MonoMethodInfo::get_retval_marshal", (Method*) -> Object* { return nullptr; }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::GetMethodBodyInternal", (Method* method) -> Object* { return bodyOf(method); }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::GetMethodFromHandleInternalType_native", (Method* method, Type* type, bool check) -> Object* {
        Class* cls = method->cls;
        if (type && check) {
            cls = type->cls;
            if (open(method->cls) != open(cls) && !subclassOf(cls, method->cls)) return nullptr;
            if (method->cls != cls && open(method->cls) == open(cls)) method = instantiatedLike(typeObject(type), method);
        } else if (type) {
            cls = type->cls;
        }
        return methodObject(method, cls);
    }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::get_name", (Object* method) -> Object* { return newString(methodFrom(method)->name); }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::get_base_method", (Object* method, bool first) -> Object* { Method* const own = methodFrom(method); Method* const found = baseOf(own, first); return found == own ? method : methodObject(found); }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::get_metadata_token", (Object* method) -> u32 { return tokenOf(methodFrom(method)); }),
    INTERNAL("System.Reflection.RuntimeConstructorInfo::get_metadata_token", (Object* method) -> u32 { return tokenOf(methodFrom(method)); }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::InternalInvoke", (Object* method, Object* self, Array* arguments, Object** thrown) -> Object* { return invokeFrom(method, self, arguments, thrown); }),
    INTERNAL("System.Reflection.RuntimeConstructorInfo::InternalInvoke", (Object* method, Object* self, Array* arguments, Object** thrown) -> Object* { return invokeFrom(method, self, arguments, thrown); }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::GetPInvoke", (Object* info, u32* flags, Object** entry, Object** library) -> void {
        const Method* method = methodFrom(info);
        if (method->definition) method = method->definition;
        Image* const image = method->cls->image;
        const u32 row = image->find(IMPL_MAP, column::MAP_MEMBER, encode(Coded::MemberForwarded, method->token));
        if (!row) return;
        *flags = image->get(IMPL_MAP, row, column::MAP_FLAGS);
        store(entry, static_cast<Object*>(newString(image->text(IMPL_MAP, row, column::MAP_NAME))));
        store(library, static_cast<Object*>(newString(image->text(MODULE_REF, image->get(IMPL_MAP, row, column::MAP_SCOPE), 0))));
    }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::MakeGenericMethod_impl", (Object* info, Array* arguments) -> Object* {
        Method* const method = methodFrom(info);
        Method* const made = instantiate(genericDefinitionOf(method), typesFrom(arguments));
        if (!made) raiseMissing();
        return methodObject(made, get<Object*>(info, fieldOf(info->cls(), "reftype")) ? typeFrom(get<Object*>(info, fieldOf(info->cls(), "reftype")))->cls : nullptr);
    }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::GetGenericArguments", (Object* info) -> Object* { const Method* const method = methodFrom(info); return typeArray({method->arguments.begin(), method->arguments.end()}); }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::GetGenericMethodDefinition_impl", (Object* info) -> Object* {
        Method* const method = methodFrom(info);
        if (!method->arguments) return nullptr;
        return genericDefinitionOf(method) == method ? info : methodObject(genericDefinitionOf(method));
    }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::get_IsGenericMethodDefinition", (Object* info) -> bool { Method* const method = methodFrom(info); return method->arguments && genericDefinitionOf(method) == method; }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::get_IsGenericMethod", (Object* info) -> bool { return methodFrom(info)->arguments.count != 0; }),
    INTERNAL("System.Reflection.RuntimeMethodInfo::get_core_clr_security_level", (Object*) -> i32 { return 0; }),
    INTERNAL("System.Reflection.RuntimeConstructorInfo::get_core_clr_security_level", (Object*) -> i32 { return 0; }),
    INTERNAL("System.Reflection.RuntimeParameterInfo::GetMetadataToken", (Object* parameter) -> u32 { return attributedBy(parameter).token; }),
    INTERNAL("System.Reflection.RuntimeParameterInfo::GetTypeModifiers", (Object*, Object*, i32, bool) -> Object* { return newArray(known.type, 0); }),
    INTERNAL("System.Runtime.Remoting.RemotingServices::GetVirtualMethod", (Object* type, Object* info) -> Object* { Method* const found = virtualTarget(typeFrom(type)->cls, methodFrom(info)); return found ? methodObject(found) : nullptr; }),

    INTERNAL("System.Reflection.PropertyInfo::internal_from_handle_type", (Property* property, Type* type) -> Object* { return propertyObject(property, type ? type->cls : nullptr); }),
    INTERNAL("System.Reflection.RuntimePropertyInfo::internal_from_handle_type", (Property* property, Type* type) -> Object* { return propertyObject(property, type ? type->cls : nullptr); }),
    INTERNAL("System.Reflection.RuntimePropertyInfo::get_property_info", (Object* info, PropertyInfo* out, u32) -> void {
        const Property* const property = propertyFrom(info);
        Class* const cls = get<Class*>(info, fieldOf(info->cls(), "klass"));
        store(&out->parent, typeObject(&cls->type));
        store(&out->declaring, typeObject(&property->parent->type));
        store(&out->name, static_cast<Object*>(newString(property->name)));
        // Private ones of a class above are out of reach here.
        const auto reach = [&](Method* method) -> Object* { return method && (accessOf(method) != 1 || method->cls == cls) ? methodObject(method, cls) : nullptr; };
        store(&out->get, reach(property->get));
        store(&out->set, reach(property->set));
        out->flags = property->flags;
    }),
    INTERNAL("System.Reflection.RuntimePropertyInfo::GetTypeModifiers", (Object*, bool) -> Object* { return newArray(known.type, 0); }),
    INTERNAL("System.Reflection.RuntimePropertyInfo::get_default_value", (Object* info) -> Object* {
        const Property* const property = propertyFrom(info);
        Object* const value = constantOf(property->parent->image, property->token, property->get ? property->get->signature()->ret : nullptr);
        if (!value) raise("InvalidOperationException");
        return value;
    }),
    INTERNAL("System.Reflection.RuntimePropertyInfo::get_metadata_token", (Object* info) -> u32 { return propertyFrom(info)->token; }),

    INTERNAL("System.Reflection.EventInfo::internal_from_handle_type", (Event* event, Type* type) -> Object* { return eventObject(event, type ? type->cls : nullptr); }),
    INTERNAL("System.Reflection.RuntimeEventInfo::get_event_info", (Object* info, EventInfo* out) -> void {
        const Event* const event = eventFrom(info);
        Class* const cls = get<Class*>(info, fieldOf(info->cls(), "klass"));
        store(&out->declaring, typeObject(&event->parent->type));
        store(&out->reflected, typeObject(&cls->type));
        store(&out->name, static_cast<Object*>(newString(event->name)));
        store(&out->add, event->add ? methodObject(event->add) : nullptr);
        store(&out->remove, event->remove ? methodObject(event->remove) : nullptr);
        store(&out->raise, event->raise ? methodObject(event->raise) : nullptr);
        // None besides those, which the library still wants to walk through.
        store(&out->others, static_cast<Object*>(newArray(KNOWN("System.Reflection", "MethodInfo"), 0)));
        out->flags = event->flags;
    }),
    INTERNAL("System.Reflection.RuntimeEventInfo::get_metadata_token", (Object* info) -> u32 { return eventFrom(info)->token; }),
};

// ---- Fields

u8* placeOf(Field* field, Object* self) {
    if (!needLayout(field->parent)) raiseMissing();
    if (field->isStatic()) {
        runStaticInit(field->parent);
        if (field->perThread) return clr::self()->statics + field->offset;
        return staticsOf(field->parent) + field->offset;
    }
    if (!self) raise(makeException("System.Reflection", "TargetException", "Non-static field requires a target"));
    if (!isInstance(self, field->parent)) raise("ArgumentException", kept("Field '" + std::string(field->name) + "' defined on type '" + nameOf(field->parent) + "' is not a field on the target object which is of type '" + nameOf(self->cls()) + "'."));
    return reinterpret_cast<u8*>(self) + field->offset;
}
Object* valueAt(const u8* at, Class* cls) { return box(cls->type.el == El::Ptr || cls->type.el == El::FnPtr ? known.i : cls, at); }
Object* fieldValue(Field* field, Object* self) {
    if (field->isLiteral()) return constantOf(field->parent->image, field->token, field->type);
    return valueAt(placeOf(field, self), field->type->cls);
}
void setValueAt(u8* at, Class* cls, Object* value) {
    if (cls->nullable) return help::unboxNullable(at, value, cls);
    if (!cls->valueType) {
        if (cls->type.el == El::Ptr) { *reinterpret_cast<void**>(at) = value ? *static_cast<void**>(value->value()) : nullptr; return; }
        return store(reinterpret_cast<Object**>(at), value);
    }
    if (value) copyValue(at, value->value(), cls);
    else memset(at, 0, cls->valueSize());
}
void setFieldValue(Field* field, Object* self, Object* value) {
    if (field->isLiteral()) raise("FieldAccessException", "Cannot set a constant field");
    setValueAt(placeOf(field, self), field->type->cls, value);
}

// A place together with its type, as C# code can hold it (TypedReference). Fields of structs are
// counted from the start of a boxed one, which has a header the place itself does not have.
struct Typed { Type* type; u8* at; Class* cls; };
u8* placeIn(const Typed* typed, Field* field) {
    needLayout(field->parent);
    if (typed->cls->valueType) return typed->at + field->offset - HEADER;
    Object* const object = *reinterpret_cast<Object**>(typed->at);
    if (!object) raiseNull();
    return reinterpret_cast<u8*>(object) + field->offset;
}

const Internal fields[] = {
    INTERNAL("System.Reflection.FieldInfo::internal_from_handle_type", (Field* field, Type* type) -> Object* {
        if (type && open(type->cls) != open(field->parent) && !subclassOf(type->cls, field->parent)) return nullptr;
        return fieldObject(field, type ? type->cls : nullptr);
    }),
    INTERNAL("System.Reflection.FieldInfo::get_marshal_info", (Object*) -> Object* { return nullptr; }),
    INTERNAL("System.Reflection.RuntimeFieldInfo::UnsafeGetValue", (Object* info, Object* self) -> Object* { return fieldValue(fieldFrom(info), self); }),
    INTERNAL("System.Reflection.RuntimeFieldInfo::GetValueInternal", (Object* info, Object* self) -> Object* { return fieldValue(fieldFrom(info), self); }),
    INTERNAL("System.Reflection.RuntimeFieldInfo::SetValueInternal", (Object* info, Object* self, Object* value) -> void { setFieldValue(fieldFrom(info), self, value); }),
    INTERNAL("System.RuntimeFieldHandle::SetValueInternal", (Object* info, Object* self, Object* value) -> void { setFieldValue(fieldFrom(info), self, value); }),
    INTERNAL("System.RuntimeFieldHandle::GetValueDirect", (Object* info, Object*, const Typed* typed, Object*) -> Object* { Field* const field = fieldFrom(info); return valueAt(placeIn(typed, field), field->type->cls); }),
    INTERNAL("System.RuntimeFieldHandle::SetValueDirect", (Object* info, Object*, const Typed* typed, Object* value, Object*) -> void { Field* const field = fieldFrom(info); setValueAt(placeIn(typed, field), field->type->cls, value); }),
    INTERNAL("System.TypedReference::InternalToObject", (const Typed* typed) -> Object* { return typed->cls->valueType ? valueAt(typed->at, typed->cls) : *reinterpret_cast<Object**>(typed->at); }),
    INTERNAL("System.TypedReference::InternalMakeTypedReference", (Typed* out, Object* target, Array* path, Object* last) -> void {
        // Each field but the first lies inside of the struct the one before it holds.
        u8* at = reinterpret_cast<u8*>(target);
        for (u64 n = 0; n < path->length; n++) {
            Field* const field = path->items<Field*>()[n];
            needLayout(field->parent);
            at += field->offset - (n ? HEADER : 0);
        }
        Type* const type = typeFrom(last);
        *out = {type, at, type->cls};
    }),
    // Older class libraries have it give the reference back, and take the last field for its type.
    INTERNAL("System.TypedReference::MakeTypedReferenceInternal", (Object* target, Array* path) -> Typed {
        u8* at = reinterpret_cast<u8*>(target);
        Field* last = nullptr;
        for (u64 n = 0; n < path->length; n++) {
            last = fieldFrom(path->items<Object*>()[n]);
            needLayout(last->parent);
            at += last->offset - (n ? HEADER : 0);
        }
        if (!last || !last->type) raise("ArgumentException");
        return {last->type, at, last->type->cls};
    }),
    INTERNAL("System.Reflection.RuntimeFieldInfo::ResolveType", (Object* info) -> Object* { const Field* const field = fieldFrom(info); if (!field->type) raiseMissing(); return typeObject(field->type); }),
    INTERNAL("System.Reflection.RuntimeFieldInfo::GetParentType", (Object* info, bool declaring) -> Object* { return typeObject(&(declaring ? fieldFrom(info)->parent : get<Class*>(info, fieldOf(info->cls(), "klass")))->type); }),
    INTERNAL("System.Reflection.RuntimeFieldInfo::GetFieldOffset", (Object* info) -> i32 { Field* const field = fieldFrom(info); needLayout(field->parent); return i32(field->offset - HEADER); }),
    INTERNAL("System.Reflection.RuntimeFieldInfo::GetRawConstantValue", (Object* info) -> Object* {
        const Field* const field = fieldFrom(info);
        if (!field->isLiteral()) raise("InvalidOperationException");
        return constantOf(field->parent->image, field->token, field->type->cls->enumType ? &enumBase(field->type->cls)->type : field->type);
    }),
    INTERNAL("System.Reflection.RuntimeFieldInfo::get_core_clr_security_level", (Object*) -> i32 { return 0; }),
    INTERNAL("System.Reflection.RuntimeFieldInfo::get_metadata_token", (Object* info) -> u32 { return fieldFrom(info)->token; }),
    INTERNAL("System.Reflection.RuntimeFieldInfo::GetTypeModifiers", (Object*, bool) -> Object* { return newArray(known.type, 0); }),
};

// ---- Assemblies, modules and names

char* copyText(const std::string& text) {
    char* const made = static_cast<char*>(sys::allocateNative(text.size() + 1));
    memcpy(made, text.c_str(), text.size() + 1);
    return made;
}
} // namespace

void fillName(NativeName* out, const AssemblyName& name, const u8* key) {
    *out = {};
    out->name = copyText(name.name);
    out->culture = copyText(name.culture);
    out->key = key;
    if (name.hasToken) for (int n = 0; n < 8; n++) snprintf(out->token + n * 2, 3, "%02x", name.token[n]);
    out->algorithm = 0x8004;
    out->flags = name.flags;
    for (int n = 0; n < 4; n++) out->version[n] = name.version[n];
}
void freeName(NativeName* name, bool whole) {
    if (!name) return;
    sys::freeNative(name->name);
    sys::freeNative(name->culture);
    name->name = name->culture = nullptr;
    if (whole) sys::freeNative(name);
}
const u8* keyOf(Image* image) {
    const Blob blob = image->blob(ASSEMBLY, 1, column::ASSEMBLY_KEY);
    return blob.size ? blob.data - (blob.size < 0x80 ? 1 : blob.size < 0x4000 ? 2 : 4) : nullptr;
}

namespace {

std::string locationOf(Object* assembly) { return assemblyFrom(assembly)->image->path; }

Object* resourceNames(Image* image) {
    Array* const all = newArray(known.string, image->rows[MANIFEST_RESOURCE]);
    for (u32 row = 1; row <= image->rows[MANIFEST_RESOURCE]; row++) store(&all->items<Object*>()[row - 1], static_cast<Object*>(newString(image->text(MANIFEST_RESOURCE, row, column::RESOURCE_NAME))));
    return all;
}
u32 resourceRow(Image* image, const std::string& name) {
    for (u32 row = 1; row <= image->rows[MANIFEST_RESOURCE]; row++) if (name == image->text(MANIFEST_RESOURCE, row, column::RESOURCE_NAME)) return row;
    return 0;
}

Array* allTypes(Image* image, bool exportedOnly) {
    std::vector<Type*> all;
    for (u32 row = 2; row <= image->rows[TYPE_DEF]; row++) {
        if (exportedOnly) {
            bool visible = true;
            for (u32 at = row; at && visible; at = at < image->nestedIn.size() ? image->nestedIn[at] : 0) { const u32 access = image->get(TYPE_DEF, at, column::TYPE_FLAGS) & 7; visible = access == 1 || access == 2; }
            if (!visible) continue;
        }
        Class* const cls = classFromDefinition(image, row);
        if (cls) all.push_back(&cls->type);
    }
    return typeArray(all, KNOWN("System", "Type"));
}

Context contextFrom(const Array* types, const Array* methods) {
    Context context;
    const Guard guard(typeLock);
    const auto list = [](const Array* array) {
        std::vector<Type*> all;
        if (array) for (u64 n = 0; n < array->length; n++) all.push_back(const_cast<Array*>(array)->items<Type*>()[n]);
        return typeArena.copy(all);
    };
    context.cls = list(types);
    context.method = list(methods);
    return context;
}
template <class F> auto resolved(Image* image, u32 token, i32* error, F find) -> decltype(find()) {
    const u32 table = token >> 24;
    const u32 row = token & 0xFFFFFF;
    if (table >= 64 || !row || row > image->rows[table]) { *error = 0; return {}; }
    const auto found = find();
    *error = 1;
    return found;
}

// The frames of an exception that was thrown, or of the thread as it runs now.
Object* newFrame(Method* method, i32 il, i32 native) {
    Class* const cls = KNOWN("System.Diagnostics", "StackFrame");
    Object* const frame = newObject(cls);
    frame->at<i32>(CLR_FIELD(cls, "ilOffset")->offset) = il;
    frame->at<i32>(CLR_FIELD(cls, "nativeOffset")->offset) = native;
    if (!known.mono2) frame->at<i64>(CLR_FIELD(cls, "methodAddress")->offset) = method->compiled ? i64(uintptr_t(method->compiled->start)) : 0;
    store(&frame->at<Object*>(CLR_FIELD(cls, "methodBase")->offset), methodObject(method));
    return frame;
}

Image* imageOf(Object* module) { return get<Image*>(module, fieldOf(module->cls(), "_impl")); }
u32 tokenOfMember(Object* member) {
    const auto is = [&](const char* name) { return isInstance(member, findKnown("System.Reflection", name)); };
    if (is("RuntimeMethodInfo") || is("RuntimeConstructorInfo")) return tokenOf(methodFrom(member));
    if (is("RuntimeFieldInfo")) return fieldFrom(member)->token;
    if (is("RuntimePropertyInfo")) return propertyFrom(member)->token;
    if (is("RuntimeEventInfo")) return eventFrom(member)->token;
    if (isInstance(member, known.type)) return typeFrom(member)->cls->token;
    raise("InvalidOperationException");
}

const Internal modules[] = {
    INTERNAL("System.Reflection.Assembly::GetTypes", (Object* assembly, bool exportedOnly) -> Object* { return allTypes(assemblyFrom(assembly)->image, exportedOnly); }),
    INTERNAL("System.Reflection.Assembly::InternalGetType", (Object* assembly, Object*, String* name, bool throws, bool ignoreCase) -> Object* {
        const std::string wanted = text(name);
        Assembly* const from = assemblyFrom(assembly);
        Type* const type = typeByName(wanted, from, ignoreCase);
        // Only types of this very assembly count, wherever they have moved.
        const Class* at = type ? type->cls : nullptr;
        while (at && (at->isArray() || at->type.el == El::Ptr)) at = at->element;
        if (at && at->image == from->image) return typeObject(type);
        if (at && from->image->exported.size()) return typeObject(type);
        if (throws) raise("TypeLoadException", kept("Could not load type '" + wanted + "' from assembly '" + assemblyFullName(from) + "'."));
        return nullptr;
    }),
    INTERNAL("System.Reflection.Assembly::InternalGetAssemblyName", (String* path, NativeName* out, Object** base) -> void {
        const std::string file = text(path);
        std::string why;
        Image* const image = openImage(file.c_str(), &why);
        if (!image || !image->rows[ASSEMBLY]) raise("BadImageFormatException", kept(file));
        AssemblyName name;
        name.name = image->name;
        name.culture = image->text(ASSEMBLY, 1, column::ASSEMBLY_CULTURE);
        for (int n = 0; n < 4; n++) name.version[n] = u16(image->get(ASSEMBLY, 1, column::ASSEMBLY_MAJOR + n));
        fillName(out, name, keyOf(image));
        store(base, static_cast<Object*>(newString("file://" + file)));
    }),
    INTERNAL("System.Reflection.Assembly::InternalGetReferencedAssemblies", (Object* assembly) -> void* {
        Image* const image = assemblyFrom(assembly)->image;
        std::vector<void*> all;
        for (u32 row = 1; row <= image->rows[ASSEMBLY_REF]; row++) {
            AssemblyName name;
            name.name = image->text(ASSEMBLY_REF, row, column::REF_NAME);
            name.culture = image->text(ASSEMBLY_REF, row, column::REF_CULTURE);
            for (int n = 0; n < 4; n++) name.version[n] = u16(image->get(ASSEMBLY_REF, row, column::REF_MAJOR + n));
            const Blob key = image->blob(ASSEMBLY_REF, row, column::REF_KEY);
            if (key.size == 8) { memcpy(name.token, key.data, 8); name.hasToken = true; }
            auto* const native = static_cast<NativeName*>(sys::allocateNative(sizeof(NativeName)));
            fillName(native, name, nullptr);
            all.push_back(native);
        }
        return newList(all);
    }),
    INTERNAL("System.Reflection.AssemblyName::ParseAssemblyName", (const char* from, NativeName* out, bool* hasVersion, bool* hasToken) -> bool {
        AssemblyName name;
        if (!parseAssemblyName(from, name)) return false;
        fillName(out, name, nullptr);
        *hasVersion = mentions(from, "Version=");
        *hasToken = mentions(from, "PublicKeyToken=");
        return true;
    }),
    INTERNAL("System.Reflection.AssemblyName::get_public_token", (u8* out, const u8* key, i32 size) -> void {
        u8 digest[20];
        sys::sha1(key, size_t(size), digest);
        for (int n = 0; n < 8; n++) out[n] = digest[19 - n];
    }),
    INTERNAL("System.Reflection.AssemblyName::GetNativeName", (Assembly* assembly) -> void* {
        // The library only reads it, for as long as the assembly lives.
        static std::unordered_map<Assembly*, NativeName*> all;
        const Guard guard(typeLock);
        NativeName*& name = all[assembly];
        if (!name) { name = new NativeName(); fillName(name, assembly->name, keyOf(assembly->image)); }
        return name;
    }),
    INTERNAL("Mono.RuntimeMarshal::FreeAssemblyName", (NativeName* name, bool whole) -> void { freeName(name, whole); }),

    INTERNAL("System.Reflection.RuntimeAssembly::get_code_base", (Object* assembly, bool) -> Object* { const std::string path = locationOf(assembly); return path.empty() ? nullptr : newString("file://" + std::string(sys::WINDOWS ? "/" : "") + path); }),
    INTERNAL("System.Reflection.RuntimeAssembly::get_location", (Object* assembly) -> Object* { return newString(locationOf(assembly)); }),
    INTERNAL("System.Reflection.RuntimeAssembly::get_fullname", (Object* assembly) -> Object* { return newString(assemblyFullName(assemblyFrom(assembly))); }),
    INTERNAL("System.Reflection.RuntimeAssembly::GetAotIdInternal", (Array*) -> bool { return false; }),
    INTERNAL("System.Reflection.RuntimeAssembly::InternalImageRuntimeVersion", (Object* assembly) -> Object* { return newString(assemblyFrom(assembly)->image->metadataVersion); }),
    INTERNAL("System.Reflection.RuntimeAssembly::get_global_assembly_cache", (Object*) -> bool { return false; }),
    INTERNAL("System.Reflection.RuntimeAssembly::get_ReflectionOnly", (Object*) -> bool { return false; }),
    INTERNAL("System.Reflection.RuntimeAssembly::get_EntryPoint", (Object* assembly) -> Object* {
        Image* const image = assemblyFrom(assembly)->image;
        Method* const main = image->entryPoint() ? methodFromToken(image, image->entryPoint(), {}) : nullptr;
        return main ? methodObject(main) : nullptr;
    }),
    INTERNAL("System.Reflection.RuntimeAssembly::GetManifestResourceNames", (Object* assembly) -> Object* { return resourceNames(assemblyFrom(assembly)->image); }),
    INTERNAL("System.Reflection.RuntimeAssembly::GetManifestResourceInternal", (Object* object, String* name, i32* size, Object** module) -> const void* {
        Assembly* const assembly = assemblyFrom(object);
        const u32 row = resourceRow(assembly->image, text(name));
        if (!row || assembly->image->get(MANIFEST_RESOURCE, row, column::RESOURCE_WHERE)) return nullptr;
        const Blob blob = assembly->image->resource(assembly->image->get(MANIFEST_RESOURCE, row, column::RESOURCE_OFFSET));
        *size = i32(blob.size);
        store(module, moduleObject(assembly));
        return blob.data;
    }),
    INTERNAL("System.Reflection.RuntimeAssembly::GetManifestResourceInfoInternal", (Object* object, String* name, Object* info) -> bool {
        if (!resourceRow(assemblyFrom(object)->image, text(name))) return false;
        // Libraries of different years name it in two ways.
        const Field* const older = findField(info->cls(), "_resourceLocation");
        info->at<i32>(older && needLayout(older->parent) ? older->offset : fieldOf(info->cls(), "<ResourceLocation>k__BackingField")->offset) = 5;
        return true;
    }),
    INTERNAL("System.Reflection.RuntimeAssembly::GetManifestModuleInternal", (Object* assembly) -> Object* { return moduleObject(assemblyFrom(assembly)); }),
    INTERNAL("System.Reflection.RuntimeAssembly::GetModulesInternal", (Object* assembly) -> Object* {
        Array* const all = newArray(KNOWN("System.Reflection", "Module"), 1);
        store(&all->items<Object*>()[0], moduleObject(assemblyFrom(assembly)));
        return all;
    }),
    INTERNAL("System.Reflection.RuntimeAssembly::GetFilesInternal", (Object*, String* name, bool) -> Object* { return name ? nullptr : newArray(known.string, 0); }),
    INTERNAL("System.Reflection.RuntimeAssembly::LoadPermissions", (Object*, void**, i32*, void**, i32*, void**, i32*) -> bool { return false; }),

    INTERNAL("System.Reflection.Assembly::GetAotId", () -> Object* { return nullptr; }),
    INTERNAL("System.Reflection.MemberInfo::get_MetadataToken", (Object* member) -> i32 { return i32(tokenOfMember(member)); }),
    INTERNAL("System.Reflection.Module::InternalGetTypes", (Object* module) -> Object* { return allTypes(imageOf(module), false); }),
    INTERNAL("System.Reflection.Module::GetGlobalType", (Object* module) -> Object* { Class* const cls = classFromDefinition(imageOf(module), 1); return cls ? typeObject(&cls->type) : nullptr; }),
    INTERNAL("System.Reflection.Module::GetHINSTANCE", (Object*) -> iptr { return -1; }),
    INTERNAL("System.Reflection.Module::GetGuidInternal", (Object* module) -> Object* {
        u8 b[16] = {};
        if (const u8* const guid = imageOf(module)->guid()) memcpy(b, guid, 16);
        return newString(format("%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[3], b[2], b[1], b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]));
    }),
    INTERNAL("System.Reflection.ParameterInfo::GetTypeModifiers", (Object*, bool) -> Object* { return newArray(known.type, 0); }),
    INTERNAL("System.Reflection.RuntimeModule::get_MetadataToken", (Object*) -> u32 { return 1; }),
    INTERNAL("System.Reflection.RuntimeModule::GetMDStreamVersion", (Image*) -> i32 { return 0x20000; }),
    INTERNAL("System.Reflection.RuntimeModule::InternalGetTypes", (Image* image) -> Object* { return allTypes(image, false); }),
    INTERNAL("System.Reflection.RuntimeModule::GetHINSTANCE", (Image*) -> iptr { return -1; }),
    INTERNAL("System.Reflection.RuntimeModule::GetGuidInternal", (Image* image, Array* out) -> void { if (image->guid()) memcpy(out->data, image->guid(), 16); }),
    INTERNAL("System.Reflection.RuntimeModule::GetGlobalType", (Image* image) -> Object* { Class* const cls = classFromDefinition(image, 1); return cls ? typeObject(&cls->type) : nullptr; }),
    INTERNAL("System.Reflection.RuntimeModule::ResolveTypeToken", (Image* image, u32 token, Array* types, Array* methods, i32* error) -> void* {
        Class* const cls = resolved(image, token, error, [&] { return classFromToken(image, token, contextFrom(types, methods)); });
        return cls ? &cls->type : nullptr;
    }),
    INTERNAL("System.Reflection.RuntimeModule::ResolveMethodToken", (Image* image, u32 token, Array* types, Array* methods, i32* error) -> void* { return resolved(image, token, error, [&] { return methodFromToken(image, token, contextFrom(types, methods)); }); }),
    INTERNAL("System.Reflection.RuntimeModule::ResolveFieldToken", (Image* image, u32 token, Array* types, Array* methods, i32* error) -> void* { return resolved(image, token, error, [&] { return fieldFromToken(image, token, contextFrom(types, methods)); }); }),
    INTERNAL("System.Reflection.RuntimeModule::ResolveStringToken", (Image* image, u32 token, i32* error) -> Object* { *error = 1; return token >> 24 == USER_STRING ? literal(image, token) : nullptr; }),
    INTERNAL("System.Reflection.RuntimeModule::ResolveMemberToken", (Image* image, u32 token, Array* types, Array* methods, i32* error) -> Object* {
        const Context context = contextFrom(types, methods);
        *error = 1;
        switch (token >> 24) {
            case TYPE_DEF: case TYPE_REF: case TYPE_SPEC: { Class* const cls = classFromToken(image, token, context); return cls ? typeObject(&cls->type) : nullptr; }
            case METHOD_DEF: case METHOD_SPEC: { Method* const method = methodFromToken(image, token, context); return method ? methodObject(method) : nullptr; }
            case FIELD: { Field* const field = fieldFromToken(image, token, context); return field ? fieldObject(field) : nullptr; }
            case MEMBER_REF: {
                const Blob blob = image->blob(MEMBER_REF, token & 0xFFFFFF, column::MEMBER_SIGNATURE);
                if (blob.size && blob.data[0] == 6) { Field* const field = fieldFromToken(image, token, context); return field ? fieldObject(field) : nullptr; }
                Method* const method = methodFromToken(image, token, context);
                return method ? methodObject(method) : nullptr;
            }
            default: *error = 0; return nullptr;
        }
    }),
    INTERNAL("System.Reflection.RuntimeModule::ResolveSignature", (Image* image, u32 token, i32* error) -> Object* {
        *error = 1;
        if (token >> 24 != STAND_ALONE_SIG || !(token & 0xFFFFFF) || (token & 0xFFFFFF) > image->rows[STAND_ALONE_SIG]) { *error = 0; return nullptr; }
        const Blob blob = image->blob(STAND_ALONE_SIG, token & 0xFFFFFF, 0);
        Array* const all = newArray(known.u1, blob.size);
        memcpy(all->data, blob.data, blob.size);
        return all;
    }),
    INTERNAL("System.Reflection.RuntimeModule::GetPEKind", (Image* image, i32* kind, i32* machine) -> void { *kind = 1; *machine = image->machine();
#if defined(__aarch64__) || defined(__arm64ec__)
        // Mod loaders ask the class library's own for the processor whose jumps they write over
        // methods, and ours are compiled for ARM whatever the game was built for.
        if (known.corlib && image == known.corlib->image) *machine = 0x1C4;
#endif
    }),

    INTERNAL("System.MonoCustomAttrs::GetCustomAttributesInternal", (Object* provider, Object* type, bool) -> Object* { return attributesOf(attributedBy(provider), type ? typeFrom(type)->cls : nullptr); }),
    INTERNAL("System.MonoCustomAttrs::GetCustomAttributesDataInternal", (Object* provider) -> Object* { return attributeData(attributedBy(provider)); }),
    INTERNAL("System.MonoCustomAttrs::IsDefinedInternal", (Object* provider, Object* type) -> bool { return isDefined(attributedBy(provider), typeFrom(type)->cls); }),
    INTERNAL("System.Reflection.CustomAttributeData::ResolveArgumentsInternal", (Object* ctor, Object* assembly, const u8* data, u32 size, Object** fixed, Object** named) -> void { attributeArguments(methodFrom(ctor), assemblyFrom(assembly)->image, data, size, fixed, named); }),

    INTERNAL("System.Diagnostics.StackFrame::get_frame_info", (i32 skip, bool, Object** method, i32* il, i32* native, Object** file, i32* line, i32* column) -> bool {
        bool found = false;
        eachFrame([&](const Frame& frame) {
            if (frame.code->wrapper || skip-- > 0) return true;
            found = true;
            store(method, methodObject(frame.method));
            *il = lineAt(frame.code, frame.pc - 4);
            *native = i32(frame.pc - u64(uintptr_t(frame.code->start)));
            return false;
        });
        *file = nullptr;
        *line = *column = 0;
        return found;
    }),
    INTERNAL("System.Diagnostics.StackTrace::get_trace", (Object* exception, i32 skip, bool) -> Object* {
        const auto* const trace = static_cast<const Array*>(get<Object*>(exception, CLR_FIELD(known.exception, "_stackTrace")));
        if (!trace) return nullptr;
        const u64 count = trace->length / 2;
        const u64* const pairs = const_cast<Array*>(trace)->items<u64>();
        Array* const all = newArray(KNOWN("System.Diagnostics", "StackFrame"), count > u64(skip) ? count - u64(skip) : 0);
        for (u64 n = u64(skip); n < count; n++) store(&all->items<Object*>()[n - u64(skip)], newFrame(reinterpret_cast<Method*>(pairs[n * 2]), i32(pairs[n * 2 + 1]), 0));
        return all;
    }),
};

// ---- The library of old players takes lists of members as arrays, and names by the text itself

template <class Member, class Make> Object* arrayFrom(void* list, const char* space, const char* name, Make make) {
    auto* const all = static_cast<GrowingList*>(list);
    Array* const out = newArray(findKnown(space, name), all->count);
    for (u32 n = 0; n < all->count; n++) store(&out->items<Object*>()[n], make(static_cast<Member*>(all->items[n])));
    sys::freeNative(all);
    return out;
}
std::string textOf(String* name) { return name ? text(name) : std::string(); }
Object* methodArray(void* list, Class* asked) { return arrayFrom<Method>(list, "System.Reflection", "MethodInfo", [&](Method* one) { return methodObject(one, asked); }); }
Object* constructorArray(void* list, Class* asked) { return arrayFrom<Method>(list, "System.Reflection", "ConstructorInfo", [&](Method* one) { return methodObject(one, asked); }); }
Object* fieldArray(void* list, Class* asked) { return arrayFrom<Field>(list, "System.Reflection", "FieldInfo", [&](Field* one) { return fieldObject(one, asked); }); }
Object* propertyArray(void* list, Class* asked) { return arrayFrom<Property>(list, "System.Reflection", "PropertyInfo", [&](Property* one) { return propertyObject(one, asked); }); }
Object* eventArray(void* list, Class* asked) { return arrayFrom<Event>(list, "System.Reflection", "EventInfo", [&](Event* one) { return eventObject(one, asked); }); }
Object* typeList(void* list) { return arrayFrom<Type>(list, "System", "Type", [](Type* one) { return typeObject(one); }); }
Class* reflectedBy(Object* type) { return type ? typeFrom(type)->cls : nullptr; }
Object* firstOf(Object* array) {
    Array* const all = static_cast<Array*>(array);
    return all->length ? all->items<Object*>()[0] : nullptr;
}
u32 caseFlag(bool anyCase) { return anyCase ? BY_NAME_ANY_CASE : BY_NAME; }

struct OlderPropertyInfo { Object *parent, *name, *get, *set; u32 flags; };

const Internal older[] = {
    INTERNAL("System.MonoType::GetFields_internal", (Object* type, u32 flags, Object* by) -> Object* { return fieldArray(fieldsOf(type, nullptr, flags, ALL), reflectedBy(by)); }),
    INTERNAL("System.MonoType::GetConstructors_internal", (Object* type, u32 flags, Object* by) -> Object* { return constructorArray(constructorsOf(type, flags), reflectedBy(by)); }),
    INTERNAL("System.MonoType::GetEvents_internal", (Object* type, u32, Object* by) -> Object* { return eventArray(eventsOf(type, nullptr, ALL), reflectedBy(by)); }),
    INTERNAL("System.MonoType::InternalGetEvent", (Object* type, String* name, u32 flags) -> Object* {
        const std::string wanted = textOf(name);
        return firstOf(eventArray(eventsOf(type, wanted.c_str(), caseFlag(flags & IGNORE_CASE)), reflectedBy(type)));
    }),
    INTERNAL("System.MonoType::GetField", (Object* type, String* name, u32 flags) -> Object* {
        if (!name) raiseNull("name");
        const std::string wanted = textOf(name);
        return firstOf(fieldArray(fieldsOf(type, wanted.c_str(), flags, caseFlag(flags & IGNORE_CASE)), reflectedBy(type)));
    }),
    INTERNAL("System.MonoType::GetMethodsByName", (Object* type, String* name, u32 flags, bool anyCase, Object* by) -> Object* {
        const std::string wanted = textOf(name);
        return methodArray(methodsOf(type, name ? wanted.c_str() : nullptr, flags, listingOf(name ? wanted.c_str() : nullptr, anyCase)), reflectedBy(by));
    }),
    INTERNAL("System.MonoType::GetPropertiesByName", (Object* type, String* name, u32 flags, bool anyCase, Object* by) -> Object* {
        const std::string wanted = textOf(name);
        return propertyArray(propertiesOf(type, name ? wanted.c_str() : nullptr, flags, listingOf(name ? wanted.c_str() : nullptr, anyCase)), reflectedBy(by));
    }),
    INTERNAL("System.MonoType::GetNestedTypes", (Object* type, u32 flags) -> Object* { return typeList(nestedOf(type, nullptr, flags, ALL)); }),
    INTERNAL("System.MonoType::GetNestedType", (Object* type, String* name, u32 flags) -> Object* {
        if (!name) raiseNull("name");
        const std::string wanted = textOf(name);
        return firstOf(typeList(nestedOf(type, wanted.c_str(), flags, caseFlag(flags & IGNORE_CASE))));
    }),
    INTERNAL("System.MonoType::GetGenericArguments", (Object* type) -> Object* {
        const Class* const cls = typeFrom(type)->cls;
        return typeArray({cls->arguments.begin(), cls->arguments.end()});
    }),
    INTERNAL("System.Type::GetGenericParameterAttributes", (Object* type) -> i32 { return parameterInfo(type)->flags; }),
    INTERNAL("System.Type::GetGenericParameterConstraints_impl", (Object* type) -> Object* {
        std::vector<Type*> all;
        for (Class** at = parameterInfo(type)->constraints; *at; at++) all.push_back(&(*at)->type);
        return typeArray(all);
    }),
    // Nothing here says how a member is handed to code outside, which only COM would ask.
    INTERNAL("System.Reflection.FieldInfo::GetUnmanagedMarshal", (Object*) -> Object* { return nullptr; }),
    INTERNAL("System.Reflection.FieldInfo::GetTypeModifiers", (Object*, bool) -> Object* { return newArray(known.type, 0); }),
    INTERNAL("System.Type::EqualsInternal", (Object* type, Object* other) -> bool { return other && isInstance(other, known.type) && typeFrom(type) == typeFrom(other); }),
    INTERNAL("System.Type::type_is_subtype_of", (Object* child, Object* parent, bool interfaces) -> bool {
        Class *const of = typeFrom(child)->cls, *const wanted = typeFrom(parent)->cls;
        if (of == wanted) return false;
        if (subclassOf(of, wanted)) return true;
        if (interfaces && needTable(of)) for (const Class* const one : of->interfaces) if (one == wanted) return true;
        return false;
    }),
    INTERNAL("System.Reflection.MonoMethod::get_base_definition", (Object* method) -> Object* { Method* const own = methodFrom(method); Method* const found = baseOf(own, true); return found == own ? method : methodObject(found); }),
    INTERNAL("System.Reflection.MethodBase::GetMethodFromHandleInternalType", (Method* method, Type* type) -> Object* {
        Class* const cls = type ? type->cls : method->cls;
        if (type && method->cls != cls && open(method->cls) == open(cls)) method = instantiatedLike(typeObject(type), method);
        return methodObject(method, cls);
    }),
    INTERNAL("System.Reflection.MonoGenericMethod::get_ReflectedType", (Object* method) -> Object* { return get<Object*>(method, fieldOf(method->cls(), "reftype")); }),
    INTERNAL("System.Reflection.MonoGenericCMethod::get_ReflectedType", (Object* method) -> Object* { return get<Object*>(method, fieldOf(method->cls(), "reftype")); }),
    INTERNAL("System.Reflection.MonoPropertyInfo::get_property_info", (Object* info, OlderPropertyInfo* out, u32) -> void {
        const Property* const property = propertyFrom(info);
        Class* const cls = get<Class*>(info, fieldOf(info->cls(), "klass"));
        store(&out->parent, typeObject(&property->parent->type));
        store(&out->name, static_cast<Object*>(newString(property->name)));
        const auto reach = [&](Method* method) -> Object* { return method && (accessOf(method) != 1 || method->cls == cls) ? methodObject(method, cls) : nullptr; };
        store(&out->get, reach(property->get));
        store(&out->set, reach(property->set));
        out->flags = property->flags;
    }),
    INTERNAL("System.Reflection.MonoPropertyInfo::GetTypeModifiers", (Object*, bool) -> Object* { return newArray(known.type, 0); }),
};

} // namespace

void addReflectionInternals() {
    addInternals(older, std::size(older));
    addInternals(types, std::size(types));
    addInternals(methods, std::size(methods));
    addInternals(fields, std::size(fields));
    addInternals(modules, std::size(modules));
    // Asked for under other names by the library of old players, and the same in all else.
    static const char* const SAME[][2] = {
        {"System.MonoType::get_attributes", "System.RuntimeTypeHandle::GetAttributes"}, {"System.MonoType::get_BaseType", "System.RuntimeTypeHandle::GetBaseType"},
        {"System.MonoType::get_Assembly", "System.RuntimeTypeHandle::GetAssembly"}, {"System.MonoType::get_Module", "System.RuntimeTypeHandle::GetModule"},
        {"System.MonoType::IsByRefImpl", "System.RuntimeTypeHandle::IsByRef"}, {"System.MonoType::IsCOMObjectImpl", "System.RuntimeTypeHandle::IsComObject"},
        {"System.MonoType::IsPointerImpl", "System.RuntimeTypeHandle::IsPointer"}, {"System.MonoType::IsPrimitiveImpl", "System.RuntimeTypeHandle::IsPrimitive"},
        {"System.MonoType::get_IsGenericParameter", "System.RuntimeTypeHandle::IsGenericVariable"},
        {"System.Type::type_is_assignable_from", "System.RuntimeTypeHandle::type_is_assignable_from"}, {"System.Type::IsInstanceOfType", "System.RuntimeTypeHandle::IsInstanceOfType"},
        {"System.Type::IsArrayImpl", "System.RuntimeTypeHandle::IsArray"}, {"System.Type::get_IsGenericTypeDefinition", "System.RuntimeTypeHandle::IsGenericTypeDefinition"},
        {"System.Type::GetGenericTypeDefinition_impl", "System.RuntimeTypeHandle::GetGenericTypeDefinition_impl"}, {"System.Type::get_IsGenericType", "System.RuntimeTypeHandle::HasInstantiation"},
        {"System.Type::MakeGenericType", "System.RuntimeType::MakeGenericType"}, {"System.Type::GetGenericParameterPosition", "System.RuntimeType::GetGenericParameterPosition"},
        {"System.Type::make_array_type", "System.RuntimeType::make_array_type"}, {"System.Type::make_byref_type", "System.RuntimeType::make_byref_type"},
        {"System.Type::MakePointerType", "System.RuntimeType::MakePointerType"}, {"System.Type::GetPacking", "System.RuntimeType::GetPacking"},
        {"System.Type::GetInterfaceMapData", "System.RuntimeType::GetInterfaceMapData"}, {"System.Type::GetTypeCodeInternal", "System.RuntimeType::GetTypeCodeImplInternal"},
        {"System.Activator::CreateInstanceInternal", "System.RuntimeType::CreateInstanceInternal"},
        {"System.Reflection.MethodBase::GetMethodBodyInternal", "System.Reflection.RuntimeMethodInfo::GetMethodBodyInternal"},
        {"System.Reflection.ParameterInfo::GetMetadataToken", "System.Reflection.RuntimeParameterInfo::GetMetadataToken"},
        {"System.Reflection.MonoEventInfo::get_event_info", "System.Reflection.RuntimeEventInfo::get_event_info"},
        {"System.TypedReference::ToObject", "System.TypedReference::InternalToObject"},
    };
    for (const auto& [name, is] : SAME) addAlias(name, is);
    // Those of a module, which the old library asks of the same handle.
    for (const char* const name : {"get_MetadataToken", "GetMDStreamVersion", "ResolveTypeToken", "ResolveMethodToken", "ResolveFieldToken", "ResolveStringToken", "ResolveMemberToken", "ResolveSignature", "GetPEKind"}) {
        static std::vector<std::string> kept;
        if (kept.capacity() < 16) kept.reserve(16);
        kept.push_back("System.Reflection.Module::" + std::string(name));
        addAlias(kept.back().c_str(), ("System.Reflection.RuntimeModule::" + std::string(name)).c_str());
    }
}

} // namespace clr
