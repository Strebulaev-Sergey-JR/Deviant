#include "emitted.h"

#include <mutex>

#include "icalls.h"
#include "reflection.h"
#include "written.h"

namespace clr {

namespace {

// What the code of these assemblies speaks of by a number. One list for all of them.
Tokens tokens;

Object* field(Object* of, const char* name) { return get<Object*>(of, fieldOf(of->cls(), name)); }
template <class T> T value(Object* of, const char* name) { return get<T>(of, fieldOf(of->cls(), name)); }
template <class T> void put(Object* of, const char* name, T what) { of->at<T>(fieldOf(of->cls(), name)->offset) = what; }
Array* list(Object* of, const char* name) { return static_cast<Array*>(field(of, name)); }
std::string string(Object* of, const char* name) { Object* const one = field(of, name); return one ? text(static_cast<String*>(one)) : std::string(); }
bool isNamed(const Class* cls, const char* name) { return cls->image == known.corlib->image && same(cls->name, name) && same(cls->space, "System.Reflection.Emit"); }

std::recursive_mutex shellLock;
std::unordered_map<Object*, Class*> shells;

// A type as soon as something speaks of it: its name and what it derives from.
Class* shellOf(Object* builder) {
    const std::lock_guard<std::recursive_mutex> guard(shellLock);
    const auto found = shells.find(builder);
    if (found != shells.end()) return found->second;
    permanent(builder);
    if (Array* const generic = list(builder, "generic_params"); generic && generic->length) raise("NotSupportedException", "Types with type parameters cannot be made while the program runs.");
    Object* const module = field(builder, "pmodule");
    Assembly* const assembly = assemblyFrom(field(module, "assemblyb"));
    Object* const around = field(builder, "nesting_type");
    Class* const outer = around ? shellOf(around) : nullptr;
    Object* const from = field(builder, "parent");
    Type* const parent = from ? typeFrom(from) : nullptr;

    const Guard types(typeLock);
    Class* const cls = newClass();
    shells.emplace(builder, cls);
    cls->image = assembly->image;
    cls->name = kept(string(builder, "tname"));
    cls->space = kept(string(builder, "nspace"));
    cls->flags = value<u32>(builder, "attrs");
    cls->outer = outer;
    cls->parent = parent ? parent->cls : nullptr;
    const Class* const up = cls->parent;
    if (up && up->image == known.corlib->image && same(up->space, "System")) {
        cls->enumType = same(up->name, "Enum");
        cls->valueType = cls->enumType || same(up->name, "ValueType");
        cls->delegate = same(up->name, "MulticastDelegate");
    }
    cls->type.el = cls->byref.el = cls->valueType ? El::Struct : El::Class;
    return cls;
}

Sig* signatureOf(Object* builder, bool constructor) {
    std::vector<Type*> params;
    if (Array* const types = list(builder, "parameters"))
        for (u64 n = 0; n < types->length; n++) params.push_back(typeFrom(types->items<Object*>()[n]));
    Object* const gives = constructor ? nullptr : field(builder, "rtype");
    Type* const ret = gives ? typeFrom(gives) : &known.voidType->type;
    const Guard guard(typeLock);
    Sig* const sig = typeArena.make<Sig>();
    sig->ret = ret;
    sig->params = typeArena.copy(params);
    sig->hasThis = !(value<u32>(builder, "attrs") & flag::STATIC);
    sig->convention = sig->hasThis ? 0x20 : 0;
    return sig;
}

Method* methodOf(Class* cls, Object* builder, bool constructor) {
    Sig* const sig = signatureOf(builder, constructor);
    const u16 flags = u16(value<u32>(builder, "attrs"));
    const u16 impl = u16(value<u32>(builder, "iattrs"));
    const std::string name = constructor ? (flags & flag::STATIC ? ".cctor" : ".ctor") : string(builder, "name");
    Written* written = nullptr;
    Object* const generator = field(builder, "ilgen");
    if (generator && !(flags & flag::ABSTRACT)) {
        written = new Written();
        written->shared = &tokens;
        written->ownCode = false;
        writeBody(*written, generator);
    }
    Method* method;
    {
        const Guard guard(typeLock);
        method = new (takeNear(sizeof(Method), 16)) Method();
        method->cls = cls;
        method->name = kept(name);
        method->flags = flags;
        if (constructor) method->flags |= flag::SPECIAL_NAME;
        method->impl = impl;
        method->sig = sig;
        method->noInline = true;
        if (written) {
            method->special = Special::Written;
            method->extra = written;
        }
    }
    // Delegates have methods the engine knows how to do, not ones with code.
    if (!written) markSpecial(cls, method);
    put<Method*>(builder, "mhandle", method);
    return method;
}

Class* create(Object* builder) {
    Class* const cls = shellOf(builder);
    if (cls->hasMethods) return cls;
    const u32 fieldCount = value<i32>(builder, "num_fields");
    const u32 methodCount = value<i32>(builder, "num_methods");

    std::vector<Class*> interfaces;
    if (Array* const all = list(builder, "interfaces"))
        for (u64 n = 0; n < all->length; n++) interfaces.push_back(typeFrom(all->items<Object*>()[n])->cls);

    Array* const fieldBuilders = list(builder, "fields");
    Span<Field> fields{reinterpret_cast<Field*>(typeArena.take(sizeof(Field) * (fieldCount + 1))), fieldCount};
    for (u32 n = 0; n < fieldCount; n++) {
        Object* const one = fieldBuilders->items<Object*>()[n];
        Field& to = *new (&fields[n]) Field();
        to.parent = cls;
        to.name = kept(string(one, "name"));
        to.flags = u16(value<u32>(one, "attrs"));
        to.type = typeFrom(field(one, "type"));
        if (cls->enumType && !to.isStatic()) cls->element = to.type->cls;
        put<Field*>(one, "handle", &to);
    }

    std::vector<Method*> methods;
    std::vector<std::pair<Method*, Method*>> overrides;
    if (Array* const constructors = list(builder, "ctors"))
        for (u64 n = 0; n < constructors->length; n++)
            if (Object* const one = constructors->items<Object*>()[n]) methods.push_back(methodOf(cls, one, true));
    Array* const methodBuilders = list(builder, "methods");
    for (u32 n = 0; n < methodCount; n++) {
        Object* const one = methodBuilders->items<Object*>()[n];
        Method* const method = methodOf(cls, one, false);
        methods.push_back(method);
        // The library of old players has room for one only.
        if (known.mono2) {
            if (Object* const instead = get<Object*>(one, fieldOf(one->cls(), "override_method"))) overrides.push_back({methodFrom(instead), method});
        } else if (Array* const instead = list(one, "override_methods"))
            for (u64 k = 0; k < instead->length; k++) overrides.push_back({methodFrom(instead->items<Object*>()[k]), method});
    }

    std::vector<Property> properties;
    if (Array* const all = list(builder, "properties")) {
        for (u64 n = 0; n < all->length; n++) {
            Object* const one = all->items<Object*>()[n];
            if (!one) continue;
            Property property{};
            property.parent = cls;
            property.name = kept(string(one, "name"));
            property.flags = u16(value<u32>(one, "attrs"));
            property.get = methodFrom(field(one, "get_method"));
            property.set = methodFrom(field(one, "set_method"));
            properties.push_back(property);
        }
    }

    const Guard guard(typeLock);
    cls->fields = fields;
    cls->methods = typeArena.copy(methods);
    for (Method* const method : cls->methods) if (method->isCctor()) cls->cctor = method;
    cls->properties = typeArena.copy(properties);
    cls->emittedInterfaces = typeArena.copy(interfaces);
    if (!overrides.empty()) cls->overrides = new std::vector<std::pair<Method*, Method*>>(overrides);
    cls->emitted = true;
    cls->hasFields = cls->hasMethods = cls->hasProperties = cls->hasEvents = true;
    return cls;
}

// The number by which code speaks of an object; the same one gets the same number.
i32 tokenFor(Object* object) {
    static std::unordered_map<Object*, i32> numbers;
    const std::lock_guard<std::recursive_mutex> guard(shellLock);
    i32& number = numbers[object];
    if (!number) number = i32(tokens.add(permanent(object)));
    return number;
}

void makeAssembly(Object* builder) {
    const std::string name = string(builder, "name");
    const Guard guard(typeLock);
    auto* const image = new Image();
    image->name = name;
    auto* const assembly = new Assembly();
    assembly->image = image;
    image->assembly = assembly;
    assembly->name.name = name;
    put<Assembly*>(builder, "_mono_assembly", assembly);
    assembly->object = builder;
    adoptObject(assembly, nullptr, builder);
}

// ---- The bytes an attribute is written down as (ECMA-335, II.23.3).

struct AttributeWriter {
    std::vector<u8> out;
    template <class T> void raw(T what) { const u8* const at = reinterpret_cast<const u8*>(&what); out.insert(out.end(), at, at + sizeof(T)); }
    void text(Object* string) {
        if (!string) { out.push_back(0xFF); return; }
        const std::string all = clr::text(static_cast<String*>(string));
        const u32 size = u32(all.size());
        if (size < 0x80) out.push_back(u8(size));
        else if (size < 0x4000) { out.push_back(u8(0x80 | size >> 8)); out.push_back(u8(size)); }
        else { out.push_back(u8(0xC0 | size >> 24)); out.push_back(u8(size >> 16)); out.push_back(u8(size >> 8)); out.push_back(u8(size)); }
        out.insert(out.end(), all.begin(), all.end());
    }
    static u8 code(const Class* cls) {
        if (cls->enumType) return 0x55;
        if (cls == known.string) return 0x0E;
        if (cls == known.object) return 0x51;
        if (cls->type.el == El::SzArray) return 0x1D;
        if (primitiveSize(cls->type.el)) return u8(cls->type.el);
        return 0x50;                                                 // System.Type
    }
    void type(Class* cls) {
        const u8 what = code(cls);
        out.push_back(what);
        if (what == 0x55) text(newString(typeName(&cls->type, Naming::Qualified).c_str()));
        if (what == 0x1D) type(cls->element);
    }
    void value(Class* cls, Object* given) {
        switch (code(cls)) {
            case 0x0E: text(given); return;
            case 0x50: text(given ? newString(typeName(typeFrom(given), Naming::Qualified).c_str()) : nullptr); return;
            case 0x51: {
                Class* const actual = given ? given->cls() : known.string;
                Class* const as = isInstance(given, known.type) ? nullptr : actual;
                if (as) type(as); else out.push_back(0x50);
                value(as ? as : known.type, given);
                return;
            }
            case 0x1D: {
                const auto* const array = static_cast<const Array*>(given);
                raw<u32>(array ? u32(array->length) : 0xFFFFFFFF);
                for (u64 n = 0; array && n < array->length; n++) {
                    Class* const element = cls->element;
                    if (element->valueType) {
                        const u32 size = element->valueSize();
                        const u8* const at = const_cast<Array*>(array)->data + n * size;
                        out.insert(out.end(), at, at + size);
                    } else {
                        value(element, const_cast<Array*>(array)->items<Object*>()[n]);
                    }
                }
                return;
            }
            default: {
                const Class* const number = cls->enumType ? cls->element : cls;
                const u32 size = primitiveSize(number->type.el);
                const u8* const at = reinterpret_cast<const u8*>(given) + HEADER;
                if (given) out.insert(out.end(), at, at + size);
                else out.insert(out.end(), size, 0);
            }
        }
    }
};

Array* attributeBlob(Object* constructor, Array* arguments, Array* properties, Array* propertyValues, Array* fields, Array* fieldValues) {
    Method* const ctor = methodFrom(constructor);
    if (!ctor) raise("NotSupportedException", "Only attributes that already exist can be put on something.");
    AttributeWriter writer;
    writer.raw<u16>(1);
    Sig* const sig = ctor->signature();
    for (u32 n = 0; n < sig->params.count; n++) writer.value(sig->params[n]->cls, arguments->items<Object*>()[n]);
    writer.raw<u16>(u16((properties ? properties->length : 0) + (fields ? fields->length : 0)));
    for (u64 n = 0; fields && n < fields->length; n++) {
        const Field* const named = fieldFrom(fields->items<Object*>()[n]);
        writer.out.push_back(0x53);
        writer.type(named->type->cls);
        writer.text(newString(named->name));
        writer.value(named->type->cls, fieldValues->items<Object*>()[n]);
    }
    for (u64 n = 0; properties && n < properties->length; n++) {
        const Property* const named = propertyFrom(properties->items<Object*>()[n]);
        Method* const one = named->get ? named->get : named->set;
        Type* const type = named->get ? one->signature()->ret : one->signature()->params[one->signature()->params.count - 1];
        writer.out.push_back(0x54);
        writer.type(type->cls);
        writer.text(newString(named->name));
        writer.value(type->cls, propertyValues->items<Object*>()[n]);
    }
    Array* const all = newArray(arrayOf(known.u1), writer.out.size());
    memcpy(all->data, writer.out.data(), writer.out.size());
    return all;
}

const Internal all[] = {
    INTERNAL("System.Reflection.Emit.AssemblyBuilder::basic_init", (Object* builder) -> void { makeAssembly(builder); }),
    INTERNAL("System.Reflection.Emit.AssemblyBuilder::UpdateNativeCustomAttributes", (Object*) -> void {}),
    INTERNAL("System.Reflection.Emit.ModuleBuilder::basic_init", (Object* module) -> void {
        Assembly* const assembly = assemblyFrom(field(module, "assemblyb"));
        put<Image*>(module, "_impl", assembly->image);
        if (!assembly->module) {
            assembly->module = module;
            adoptObject(assembly, assembly, module);
        }
    }),
    INTERNAL("System.Reflection.Emit.ModuleBuilder::set_wrappers_type", (Object*, Object*) -> void {}),
    INTERNAL("System.Reflection.Emit.ModuleBuilder::build_metadata", (Object*) -> void {}),
    INTERNAL("System.Reflection.Emit.ModuleBuilder::getUSIndex", (Object*, Object* string) -> i32 { return tokenFor(string); }),
    INTERNAL("System.Reflection.Emit.ModuleBuilder::getToken", (Object*, Object* member, bool) -> i32 { if (!member) raiseNull("member"); return tokenFor(member); }),
    INTERNAL("System.Reflection.Emit.ModuleBuilder::getMethodToken", (Object*, Object* method, Array*) -> i32 { if (!method) raiseNull("method"); return tokenFor(method); }),
    INTERNAL("System.Reflection.Emit.ModuleBuilder::RegisterToken", (Object*, Object*, i32) -> void {}),
    INTERNAL("System.Reflection.Emit.ModuleBuilder::GetRegisteredToken", (Object*, i32 token) -> Object* { return tokens.at(u32(token)); }),
    // Nothing is written to a file: such an assembly lives only while the program does.
    INTERNAL("System.Reflection.Emit.ModuleBuilder::WriteToFile", (Object*, iptr) -> void { raise("NotSupportedException", "An assembly made while the program runs cannot be saved."); }),
    INTERNAL("System.Reflection.Emit.SignatureHelper::get_signature_local", (Object*) -> Array* { raise("NotSupportedException"); }),
    INTERNAL("System.Reflection.Emit.SignatureHelper::get_signature_field", (Object*) -> Array* { raise("NotSupportedException"); }),
    INTERNAL("System.Reflection.Emit.TypeBuilder::create_runtime_class", (Object* builder) -> Object* { return typeObject(&create(builder)->type); }),
    // The library of old players names the builder twice, tells it of a type before it is made, and
    // asks for tokens without saying of which kind.
    INTERNAL("System.Reflection.Emit.TypeBuilder::create_runtime_class(System.Reflection.Emit.TypeBuilder)", (Object*, Object* builder) -> Object* { return typeObject(&create(builder)->type); }),
    INTERNAL("System.Reflection.Emit.TypeBuilder::setup_internal_class", (Object*, Object*) -> void {}),
    INTERNAL("System.Reflection.Emit.TypeBuilder::create_internal_class", (Object*, Object*) -> void {}),
    INTERNAL("System.Reflection.Emit.TypeBuilder::setup_generic_class", (Object*) -> void {}),
    INTERNAL("System.Reflection.Emit.TypeBuilder::create_generic_class", (Object*) -> void {}),
    INTERNAL("System.Reflection.Emit.ModuleBuilder::getToken(System.Reflection.Emit.ModuleBuilder,object)", (Object*, Object* member) -> i32 { if (!member) raiseNull("member"); return tokenFor(member); }),
    INTERNAL("System.Reflection.Emit.EnumBuilder::setup_enum_type", (Object*, Object*) -> void {}),
    INTERNAL("System.Reflection.Emit.CustomAttributeBuilder::GetBlob", (Object*, Object* constructor, Array* arguments, Array* properties, Array* propertyValues, Array* fields, Array* fieldValues) -> Array* {
        return attributeBlob(constructor, arguments, properties, propertyValues, fields, fieldValues);
    }),
};

} // namespace

Type* emittedType(Object* object) {
    if (!object) return nullptr;
    const Class* const cls = object->cls();
    if (isNamed(cls, "TypeBuilder")) return &shellOf(object)->type;
    if (isNamed(cls, "EnumBuilder")) return &shellOf(field(object, "_tb"))->type;
    return nullptr;
}

void addEmittedInternals() { addInternals(all, std::size(all)); }

} // namespace clr
