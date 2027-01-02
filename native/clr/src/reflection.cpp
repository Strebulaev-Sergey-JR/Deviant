#include "emitted.h"
#include "reflection.h"
#include "core.h"

#include <map>

#include "helpers.h"
#include "icalls.h"

namespace clr {

// ---- Names

static void escaped(std::string& out, const char* text) {
    for (; *text; text++) {
        if (strchr(",+&*[]\\", *text)) out += '\\';
        out += *text;
    }
}

std::string assemblyFullName(const Assembly* assembly) { return assembly->name.full(); }

static void write(std::string& out, const Type* type, Naming naming, bool within) {
    const Class* const cls = type->cls;
    const Naming inner = naming == Naming::Qualified ? Naming::Full : naming;
    const Class* owner = cls;
    if (cls->isArray()) {
        write(out, &cls->element->type, inner, false);
        out += '[';
        if (cls->type.el == El::Array) out += cls->rank == 1 ? "*" : std::string(size_t(cls->rank - 1), ',');
        out += ']';
        owner = cls->element;
    } else if (cls->type.el == El::Ptr) {
        write(out, &cls->element->type, inner, false);
        out += '*';
        owner = cls->element;
    } else if (cls->type.el == El::Var || cls->type.el == El::MVar) {
        out += cls->name;
        if (type->byref) out += '&';
        return;
    } else {
        const Class* const open = cls->definition ? cls->definition : cls;
        if (open->outer) {
            write(out, &open->outer->type, naming, true);
            out += naming == Naming::Plain ? '.' : '+';
        } else if (*cls->space) {
            if (naming == Naming::Plain) out += cls->space; else escaped(out, cls->space);
            out += '.';
        }
        if (naming == Naming::Plain) out.append(cls->name, strcspn(cls->name, "`"));
        else escaped(out, cls->name);
        if (within) return;
        if (cls->definition || (cls->arguments && naming < Naming::Full)) {
            const Naming each = naming == Naming::Full ? Naming::Qualified : naming;
            out += naming == Naming::Plain ? '<' : '[';
            for (u32 n = 0; n < cls->arguments.count; n++) {
                if (n) out += ',';
                const bool boxed = naming >= Naming::Full && cls->arguments[n]->el != El::Var;
                if (boxed) out += '[';
                write(out, cls->arguments[n], each, false);
                if (boxed) out += ']';
            }
            out += naming == Naming::Plain ? '>' : ']';
        }
    }
    if (type->byref) out += '&';
    if (naming == Naming::Qualified && owner->image && owner->image->assembly) out += ", " + assemblyFullName(owner->image->assembly);
}

std::string typeName(const Type* type, Naming naming) {
    std::string out;
    write(out, type, naming, false);
    return out;
}

namespace {

// The other way round.
struct NameReader {
    std::string_view text;
    size_t at = 0;
    Assembly* from;
    bool ignoreCase;

    char peek() const { return at < text.size() ? text[at] : 0; }
    void skipSpace() { while (peek() == ' ') at++; }
    // Up to a sign that means something.
    std::string word(const char* ends) {
        std::string out;
        while (at < text.size() && !strchr(ends, text[at])) {
            if (text[at] == '\\' && at + 1 < text.size()) at++;
            out += text[at++];
        }
        return out;
    }

    Type* read(bool nested) {
        skipSpace();
        std::vector<std::string> names{word("+,&*[]")};
        while (peek() == '+') { at++; names.push_back(word("+,&*[]")); }
        std::vector<std::vector<size_t>> none;
        // What follows the name is applied once the type is known, and which assembly it is in comes last.
        std::vector<Type*> arguments;
        std::string marks;
        std::vector<u32> ranks;
        bool any = false;
        while (peek() == '[' || peek() == '*' || peek() == '&') {
            const char mark = text[at++];
            if (mark != '[') { marks += mark; ranks.push_back(0); continue; }
            skipSpace();
            if (peek() == ']') { at++; marks += '['; ranks.push_back(0); continue; }
            if (peek() == ',' || peek() == '*') {
                u32 rank = 1;
                while (peek() == ',' || peek() == '*' || peek() == ' ') { rank += peek() == ','; at++; }
                if (peek() != ']') return nullptr;
                at++;
                marks += '[';
                ranks.push_back(rank);
                continue;
            }
            if (any) return nullptr;
            any = true;
            for (;;) {
                skipSpace();
                const bool boxed = peek() == '[';
                if (boxed) at++;
                Type* const argument = NameReader{text, at, from, ignoreCase}.inner(*this, boxed);
                if (!argument) return nullptr;
                arguments.push_back(argument);
                skipSpace();
                if (boxed) { if (peek() != ']') return nullptr; at++; skipSpace(); }
                if (peek() == ',') { at++; continue; }
                if (peek() != ']') return nullptr;
                at++;
                break;
            }
        }
        skipSpace();
        Assembly* assembly = nullptr;
        bool told = false;
        if (peek() == ',' && !nested) {
            at++;
            std::string rest;
            while (at < text.size() && peek() != ']') rest += text[at++];
            AssemblyName name;
            if (!parseAssemblyName(rest, name)) return nullptr;
            told = true;
            assembly = findAssembly(name, from);
            if (!assembly) return nullptr;
        }
        Class* cls = nullptr;
        if (told) cls = find(names, assembly->image);
        else {
            if (from) cls = find(names, from->image);
            if (!cls) cls = find(names, known.corlib->image);
        }
        if (!cls) return nullptr;
        if (!arguments.empty()) {
            if (cls->arguments.count != arguments.size()) return nullptr;
            cls = instantiate(cls, arguments);
            if (!cls) return nullptr;
        }
        Type* type = &cls->type;
        for (size_t n = 0; n < marks.size(); n++) {
            if (type->byref) return nullptr;
            if (marks[n] == '&') type = &type->cls->byref;
            else if (marks[n] == '*') type = &pointerTo(type)->type;
            else type = &(ranks[n] ? arrayOf(type->cls, ranks[n]) : arrayOf(type->cls))->type;
        }
        return type;
    }
    Type* inner(NameReader& outer, bool boxed) {
        Type* const type = read(!boxed);
        outer.at = at;
        return type;
    }
    Class* find(const std::vector<std::string>& names, Image* image) const {
        const std::string& first = names[0];
        const size_t dot = first.rfind('.');
        const std::string space = dot == std::string::npos ? "" : first.substr(0, dot), name = dot == std::string::npos ? first : first.substr(dot + 1);
        Class* cls = findClass(image, space.c_str(), name.c_str(), ignoreCase);
        for (size_t n = 1; cls && n < names.size(); n++) cls = findNested(cls, names[n].c_str(), ignoreCase);
        return cls;
    }
};

} // namespace

Type* typeByName(std::string_view name, Assembly* from, bool ignoreCase) {
    NameReader reader{name, 0, from, ignoreCase};
    if (name.empty()) return nullptr;
    Type* const type = reader.read(false);
    reader.skipSpace();
    return reader.at >= name.size() ? type : nullptr;
}

// ---- Objects. Each is made once, and lives as long as what it stands for.

namespace {
std::recursive_mutex objectLock;
std::map<std::pair<const void*, const void*>, Object*> objects;

template <class F> Object* once(const void* of, const void* asked, F make) {
    {
        const Guard guard(objectLock);
        const auto found = objects.find({of, asked});
        if (found != objects.end()) return found->second;
    }
    Object* const made = make();
    const Guard guard(objectLock);
    Object*& kept = objects[{of, asked}];
    if (!kept) kept = permanent(made);
    return kept;
}
void set(Object* object, const char* field, Object* value) { store(&object->at<Object*>(fieldOf(object->cls(), field)->offset), value); }
template <class T> void put(Object* object, const char* field, T value) { object->at<T>(fieldOf(object->cls(), field)->offset) = value; }
}

// Older class libraries have a class of their own name below the one that newer ones make objects of.
Class* reflected(const char* older, const char* newer, const char* oldest = nullptr) {
    Class* cls = findKnown("System.Reflection", older);
    if (!cls) cls = findKnown("System.Reflection", newer);
    return cls || !oldest ? cls : findKnown("System.Reflection", oldest);
}

Object* typeObject(Type* type) {
    Object*& place = type->byref ? type->cls->byrefObject : type->cls->typeObject;
    if (Object* const known = std::atomic_ref<Object*>(place).load(std::memory_order_acquire)) return known;
    const Guard guard(objectLock);
    if (place) return place;
    // The one place that knows of it is not looked at by the collector, so it is kept for good.
    Type* const own = type->byref ? &type->cls->byref : &type->cls->type;
    Object* const object = permanent(newObject(known.runtimeType));
    if (known.core) object->at<u8*>(CLR_FIELD(known.runtimeType, "m_handle")->offset) = core::methodTable(own);
    else object->at<Type*>(CLR_FIELD(known.type, "_impl")->offset) = own;
    std::atomic_ref<Object*>(place).store(object, std::memory_order_release);
    return object;
}
Type* typeFrom(Object* object) {
    if (!object) return nullptr;
    if (!isInstance(object, known.type)) raise("ArgumentException", "Type must be a type provided by the runtime.");
    if (known.core) {
        if (object->cls() != known.runtimeType) raise("ArgumentException", "Type must be a type provided by the runtime.");
        return core::typeOfTable(get<u8*>(object, CLR_FIELD(known.runtimeType, "m_handle")));
    }
    Type* const type = get<Type*>(object, CLR_FIELD(known.type, "_impl"));
    return type ? type : emittedType(object);
}

Object* methodObject(Method* method, Class* asked) {
    if (!asked) asked = method->cls;
    return once(method, asked, [&] {
        const bool ctor = method->isCtor() || method->isCctor();
        Object* const object = newObject(ctor ? reflected("MonoCMethod", "RuntimeConstructorInfo") : reflected("MonoMethod", "RuntimeMethodInfo"));
        put<Method*>(object, "mhandle", method);
        set(object, "reftype", typeObject(&asked->type));
        return object;
    });
}
Method* methodFrom(Object* object) { return object ? get<Method*>(object, fieldOf(object->cls(), "mhandle")) : nullptr; }

Object* fieldObject(Field* field, Class* asked) {
    if (!asked) asked = field->parent;
    return once(field, asked, [&] {
        Object* const object = newObject(reflected("MonoField", "RuntimeFieldInfo"));
        put<Class*>(object, "klass", asked);
        put<Field*>(object, "fhandle", field);
        set(object, "name", newString(field->name));
        put<i32>(object, "attrs", field->flags);
        if (field->type) set(object, "type", typeObject(field->type));
        return object;
    });
}
Field* fieldFrom(Object* object) {
    if (!object) return nullptr;
    // A FieldBuilder names what it has become otherwise.
    return get<Field*>(object, fieldOf(object->cls(), same(object->cls()->name, "FieldBuilder") ? "handle" : "fhandle"));
}

Object* propertyObject(Property* property, Class* asked) {
    if (!asked) asked = property->parent;
    return once(property, asked, [&] {
        Object* const object = newObject(reflected("MonoProperty", "RuntimePropertyInfo"));
        put<Class*>(object, "klass", asked);
        put<Property*>(object, "prop", property);
        return object;
    });
}
Property* propertyFrom(Object* object) { return object ? get<Property*>(object, fieldOf(object->cls(), "prop")) : nullptr; }

Object* eventObject(Event* event, Class* asked) {
    if (!asked) asked = event->parent;
    return once(event, asked, [&] {
        Object* const object = newObject(reflected("MonoEvent", "RuntimeEventInfo"));
        put<Class*>(object, "klass", asked);
        put<Event*>(object, "handle", event);
        return object;
    });
}
Event* eventFrom(Object* object) { return object ? get<Event*>(object, fieldOf(object->cls(), "handle")) : nullptr; }

Object* assemblyObject(Assembly* assembly) {
    return once(assembly, nullptr, [&] {
        Object* const object = newObject(reflected("MonoAssembly", "RuntimeAssembly", "Assembly"));
        put<Assembly*>(object, "_mono_assembly", assembly);
        assembly->object = object;
        return object;
    });
}
void adoptObject(const void* of, const void* asked, Object* object) {
    const Guard guard(objectLock);
    objects[{of, asked}] = permanent(object);
}
Assembly* assemblyFrom(Object* object) { return object ? get<Assembly*>(object, fieldOf(object->cls(), "_mono_assembly")) : nullptr; }

Object* moduleObject(Assembly* assembly) {
    return once(assembly, assembly, [&] {
        Object* const object = newObject(reflected("MonoModule", "RuntimeModule", "Module"));
        Image* const image = assembly->image;
        const char* const name = image->text(MODULE, 1, 1);
        put<Image*>(object, "_impl", image);
        set(object, "assembly", assemblyObject(assembly));
        set(object, "fqname", newString(image->path));
        set(object, "name", newString(name));
        set(object, "scopename", newString(name));
        put<i32>(object, "token", 1);
        return object;
    });
}

u32 tokenOf(const Method* method) { return method->definition ? tokenOf(method->definition) : method->token; }

// ---- Parameters

// The value written down for a field, a parameter or a property.
Object* constantOf(Image* image, u32 token, Type* type) {
    const u32 row = image->find(CONSTANT, column::CONSTANT_PARENT, encode(Coded::HasConstant, token));
    if (!row) return nullptr;
    const El el = El(image->get(CONSTANT, row, column::CONSTANT_TYPE) & 0xFF);
    const Blob blob = image->blob(CONSTANT, row, column::CONSTANT_VALUE);
    if (el == El::String) { std::u16string text(blob.size / 2, 0); memcpy(text.data(), blob.data, blob.size / 2 * 2); return newString(text.data(), text.size()); }
    if (el == El::Class) return nullptr;
    Class* cls = type ? type->cls : nullptr;
    if (cls && cls->nullable) cls = cls->arguments[0]->cls;
    if (!cls || !cls->valueType || cls->storage() != el) {
        switch (el) {
            case El::Bool: cls = known.boolean; break;
            case El::Char: cls = known.character; break;
            case El::I1: cls = known.i1; break;
            case El::U1: cls = known.u1; break;
            case El::I2: cls = known.i2; break;
            case El::U2: cls = known.u2; break;
            case El::I4: cls = known.i4; break;
            case El::U4: cls = known.u4; break;
            case El::I8: cls = known.i8; break;
            case El::U8: cls = known.u8; break;
            case El::R4: cls = known.r4; break;
            case El::R8: cls = known.r8; break;
            default: return nullptr;
        }
    }
    u64 value = 0;
    memcpy(&value, blob.data, std::min(blob.size, 8u));
    return box(cls, &value);
}

Array* parameterObjects(Method* method, Object* member) {
    Sig* const sig = method->signature();
    Class* const cls = reflected("MonoParameterInfo", "RuntimeParameterInfo", "ParameterInfo");
    Array* const all = newArray(KNOWN("System.Reflection", "ParameterInfo"), sig->params.count);
    const Method* const from = method->definition ? method->definition : method;
    Image* const image = from->cls->image;
    std::vector<u32> rows(sig->params.count + 1);
    if (from->token >> 24 == METHOD_DEF) {
        u32 first, last;
        image->range(METHOD_DEF, from->token & 0xFFFFFF, column::METHOD_PARAMS, PARAM, first, last);
        for (u32 row = first; row < last; row++) if (const u32 number = image->get(PARAM, row, column::PARAM_SEQUENCE); number < rows.size()) rows[number] = row;
    }
    for (u32 n = 0; n < sig->params.count; n++) {
        Object* const one = newObject(cls);
        store(&all->items<Object*>()[n], one);
        const u32 row = rows[n + 1], flags = row ? image->get(PARAM, row, column::PARAM_FLAGS) : 0;
        set(one, "ClassImpl", typeObject(sig->params[n]));
        set(one, "MemberImpl", member);
        put<i32>(one, "PositionImpl", i32(n));
        put<u32>(one, "AttrsImpl", flags);
        if (row) set(one, "NameImpl", newString(image->text(PARAM, row, column::PARAM_NAME)));
        Object* standard = nullptr;
        if (flags & 0x1000) standard = constantOf(image, PARAM << 24 | row, sig->params[n]);
        else standard = KNOWN("System", "DBNull") ? *reinterpret_cast<Object**>(staticsOf(KNOWN("System", "DBNull")) + (runStaticInit(KNOWN("System", "DBNull")), CLR_FIELD(KNOWN("System", "DBNull"), "Value")->offset)) : nullptr;
        set(one, "DefaultValueImpl", standard);
    }
    return all;
}

// ---- Attributes

Attributed attributedBy(Object* provider) {
    if (!provider) raiseNull("obj");
    Class* const cls = provider->cls();
    if (isInstance(provider, known.type)) {
        const Class* of = typeFrom(provider)->cls;
        if (of->definition) of = of->definition;
        if (of->type.el == El::Var || of->type.el == El::MVar || of->isArray() || of->type.el == El::Ptr) return {};
        return {of->image, of->token};
    }
    if (isInstance(provider, KNOWN("System.Reflection", "RuntimeMethodInfo")) || isInstance(provider, KNOWN("System.Reflection", "RuntimeConstructorInfo"))) {
        const Method* const method = methodFrom(provider);
        const Method* const from = method->definition ? method->definition : method;
        return from->token ? Attributed{from->cls->image, from->token} : Attributed{};
    }
    if (isInstance(provider, KNOWN("System.Reflection", "RuntimeFieldInfo"))) { const Field* const field = fieldFrom(provider); return {field->parent->image, field->token}; }
    if (isInstance(provider, KNOWN("System.Reflection", "RuntimePropertyInfo"))) { const Property* const property = propertyFrom(provider); return {property->parent->image, property->token}; }
    if (isInstance(provider, KNOWN("System.Reflection", "RuntimeEventInfo"))) { const Event* const event = eventFrom(provider); return {event->parent->image, event->token}; }
    if (isInstance(provider, KNOWN("System.Reflection", "RuntimeAssembly"))) return {assemblyFrom(provider)->image, ASSEMBLY << 24 | 1};
    if (isInstance(provider, KNOWN("System.Reflection", "RuntimeModule"))) return {get<Image*>(provider, fieldOf(cls, "_impl")), 1};
    if (isInstance(provider, KNOWN("System.Reflection", "ParameterInfo"))) {
        Object* const member = get<Object*>(provider, fieldOf(cls, "MemberImpl"));
        const i32 position = get<i32>(provider, fieldOf(cls, "PositionImpl"));
        const Method* method = nullptr;
        if (member && isInstance(member, KNOWN("System.Reflection", "RuntimePropertyInfo"))) { const Property* const property = propertyFrom(member); method = property->get ? property->get : property->set; }
        else if (member && findField(member->cls(), "mhandle")) method = methodFrom(member);
        if (!method) return {};
        if (method->definition) method = method->definition;
        if (method->token >> 24 != METHOD_DEF) return {};
        Image* const image = method->cls->image;
        u32 first, last;
        image->range(METHOD_DEF, method->token & 0xFFFFFF, column::METHOD_PARAMS, PARAM, first, last);
        for (u32 row = first; row < last; row++) if (image->get(PARAM, row, column::PARAM_SEQUENCE) == u32(position + 1)) return {image, PARAM << 24 | row};
        return {};
    }
    raise("NotSupportedException", kept(nameOf(cls)));
}

Class* attributeClass(Image* image, u32 row, Method** ctor) {
    const u32 token = decode(Coded::CustomAttributeType, image->get(CUSTOM_ATTRIBUTE, row, column::ATTRIBUTE_TYPE));
    Method* const method = methodFromToken(image, token, {});
    if (!method) return nullptr;
    if (ctor) *ctor = method;
    return method->cls;
}

namespace {

struct Decoder {
    Image* image;
    Reader reader;

    // Which type a value is of, as it is written in front of a named one or inside of an object.
    Type* kind() {
        const El el = El(reader.byte());
        switch (int(el)) {
            case 0x50: return &known.type->type;
            case 0x51: return &known.object->type;
            case 0x55: {
                std::string name;
                reader.text(name);
                Type* const type = typeByName(name, image->assembly, false);
                if (!type) raise("TypeLoadException", kept(name));
                return type;
            }
            case int(El::SzArray): return &arrayOf(kind()->cls)->type;
            default: break;
        }
        switch (el) {
            case El::Bool: return &known.boolean->type;
            case El::Char: return &known.character->type;
            case El::I1: return &known.i1->type;
            case El::U1: return &known.u1->type;
            case El::I2: return &known.i2->type;
            case El::U2: return &known.u2->type;
            case El::I4: return &known.i4->type;
            case El::U4: return &known.u4->type;
            case El::I8: return &known.i8->type;
            case El::U8: return &known.u8->type;
            case El::R4: return &known.r4->type;
            case El::R8: return &known.r8->type;
            case El::String: return &known.string->type;
            default: raise("CustomAttributeFormatException", "Binary format of the specified custom attribute was invalid.");
        }
    }
    // Always as an object; told is what it was written as.
    Object* value(Type* type, Type** told = nullptr) {
        Class* const cls = type->cls;
        if (told) *told = type;
        if (cls == known.string) {
            std::string text;
            return reader.text(text) ? newString(text) : nullptr;
        }
        if (cls == known.type || cls == known.runtimeType) {
            std::string name;
            if (!reader.text(name)) return nullptr;
            Type* const found = typeByName(name, image->assembly, false);
            if (!found) raise("TypeLoadException", kept("Could not load type '" + name + "'"));
            return typeObject(found);
        }
        if (cls == known.object) { Type* const inner = kind(); return value(inner, told); }
        if (cls->type.el == El::SzArray) {
            const u32 count = reader.raw<u32>();
            if (count == 0xFFFFFFFF) return nullptr;
            if (count > size_t(reader.end - reader.at)) raise("CustomAttributeFormatException", "Binary format of the specified custom attribute was invalid.");
            Array* const array = newArrayOf(cls, count);
            for (u32 n = 0; n < count; n++) {
                Object* const item = value(&cls->element->type);
                if (cls->element->valueType) memcpy(array->data + n * cls->elementSize, item->value(), cls->elementSize);
                else store(&array->items<Object*>()[n], item);
            }
            return array;
        }
        if (!cls->valueType || !needLayout(cls)) raise("CustomAttributeFormatException", "Binary format of the specified custom attribute was invalid.");
        const u32 size = cls->valueSize();
        u64 raw = 0;
        if (size > 8 || size > size_t(reader.end - reader.at)) raise("CustomAttributeFormatException", "Binary format of the specified custom attribute was invalid.");
        memcpy(&raw, reader.at, size);
        reader.at += size;
        return box(cls, &raw);
    }
};

struct Named { bool isField; std::string name; Type* type; Object* value; };

} // namespace

Object* makeAttribute(Image* image, u32 row) {
    Method* ctor = nullptr;
    Class* const cls = attributeClass(image, row, &ctor);
    if (!cls) raiseMissing();
    const Blob blob = image->blob(CUSTOM_ATTRIBUTE, row, column::ATTRIBUTE_VALUE);
    Object* const attribute = newObject(cls);
    Sig* const sig = ctor->signature();
    Decoder decoder{image, {blob.data, blob.data + blob.size}};
    // Values are held by an array until the call is over.
    Array* const held = newArray(known.object, sig->params.count);
    std::vector<void*> arguments(sig->params.count);
    if (blob.size) {
        if (decoder.reader.raw<u16>() != 1) raise("CustomAttributeFormatException", "Binary format of the specified custom attribute was invalid.");
        for (u32 n = 0; n < sig->params.count; n++) {
            Object* const value = decoder.value(sig->params[n]);
            store(&held->items<Object*>()[n], value);
            arguments[n] = sig->params[n]->cls->valueType ? value->value() : static_cast<void*>(value);
        }
    }
    invoke(ctor, attribute, arguments.data(), nullptr);
    const u32 count = blob.size ? decoder.reader.raw<u16>() : 0;
    for (u32 n = 0; n < count; n++) {
        const u8 what = decoder.reader.byte();
        Type* const type = decoder.kind();
        std::string name;
        decoder.reader.text(name);
        Object* const value = decoder.value(type);
        if (what == 0x53) {
            Field* const field = findField(cls, name.c_str());
            if (!field) raise("CustomAttributeFormatException", kept("Could not find a field with name " + name));
            needLayout(field->parent);
            u8* const at = reinterpret_cast<u8*>(attribute) + field->offset;
            if (isReference(field->type)) store(reinterpret_cast<Object**>(at), value);
            else if (value) copyValue(at, value->value(), field->type->cls);
        } else {
            Method* setter = nullptr;
            for (Class* at = cls; at && !setter; at = at->parent) {
                needProperties(at);
                for (const Property& property : at->properties) if (property.set && same(property.name, name.c_str())) { setter = property.set; break; }
            }
            if (!setter) raise("CustomAttributeFormatException", kept("Could not find a property with name " + name));
            void* given[] = {setter->signature()->params[0]->cls->valueType ? value->value() : static_cast<void*>(value)};
            invoke(setter->isVirtual() ? virtualTarget(cls, setter) : setter, attribute, given, nullptr);
        }
    }
    std::atomic_signal_fence(std::memory_order_seq_cst);
    return held->length == sig->params.count ? attribute : nullptr;
}

Array* attributesOf(const Attributed& of, Class* wanted) {
    std::vector<u32> rows;
    if (of.image) {
        u32 first, last;
        attributesOf(of.image, of.token, first, last);
        for (u32 row = first; row < last; row++) {
            Class* const cls = attributeClass(of.image, row);
            // One whose type is not there is no reason to fail when others are asked for.
            if (!cls) { if (wanted) continue; raiseMissing(); }
            if (!wanted || assignable(cls, wanted)) rows.push_back(row);
        }
    }
    Array* const all = newArray(known.attribute, rows.size());
    for (size_t n = 0; n < rows.size(); n++) store(&all->items<Object*>()[n], makeAttribute(of.image, rows[n]));
    return all;
}
bool isDefined(const Attributed& of, Class* wanted) {
    if (!of.image) return false;
    u32 first, last;
    attributesOf(of.image, of.token, first, last);
    for (u32 row = first; row < last; row++) if (Class* const cls = attributeClass(of.image, row); cls && assignable(cls, wanted)) return true;
    return false;
}

Array* attributeData(const Attributed& of) {
    u32 first = 0, last = 0;
    if (of.image) attributesOf(of.image, of.token, first, last);
    Class* const cls = KNOWN("System.Reflection", "CustomAttributeData");
    Array* const all = newArray(cls, last - first);
    static Method* const make = [&] {
        needMethods(cls);
        for (Method* const method : cls->methods) if (method->isCtor() && method->signature()->params.count == 4) return method;
        return static_cast<Method*>(nullptr);
    }();
    if (!make) raise("NotSupportedException");
    for (u32 row = first; row < last; row++) {
        Method* ctor = nullptr;
        if (!attributeClass(of.image, row, &ctor)) raiseMissing();
        const Blob blob = of.image->blob(CUSTOM_ATTRIBUTE, row, column::ATTRIBUTE_VALUE);
        Object* const one = newObject(cls);
        store(&all->items<Object*>()[row - first], one);
        const void* data = blob.data;
        u32 size = blob.size;
        void* given[] = {methodObject(ctor), assemblyObject(of.image->assembly), &data, &size};
        invoke(make, one, given, nullptr);
    }
    return all;
}

void attributeArguments(Method* ctor, Image* image, const u8* data, u32 size, Object** fixed, Object** named) {
    Class *const typed = KNOWN("System.Reflection", "CustomAttributeTypedArgument"), *const namedClass = KNOWN("System.Reflection", "CustomAttributeNamedArgument");
    Sig* const sig = ctor->signature();
    Decoder decoder{image, {data, data + size}};
    if (size) decoder.reader.raw<u16>();
    static Method* const makeTyped = constructorOf(typed, {known.type, known.object});
    static Method* const makeNamed = constructorOf(namedClass, {KNOWN("System.Reflection", "MemberInfo"), known.object});
    if (!makeTyped || !makeNamed) raise("NotSupportedException");
    const auto make = [&](Type* type, Object* value) {
        Object* const one = newObject(typed);
        void* given[] = {typeObject(type), value};
        invoke(makeTyped, one->value(), given, nullptr);
        return one;
    };
    Array* const all = newArray(known.object, size ? sig->params.count : 0);
    store(fixed, static_cast<Object*>(all));
    for (u32 n = 0; n < all->length; n++) {
        Type* told;
        Object* const value = decoder.value(sig->params[n], &told);
        store(&all->items<Object*>()[n], make(told, value));
    }
    const u32 count = size ? decoder.reader.raw<u16>() : 0;
    Array* const rest = newArray(known.object, count);
    store(named, static_cast<Object*>(rest));
    for (u32 n = 0; n < count; n++) {
        const u8 what = decoder.reader.byte();
        Type* const type = decoder.kind();
        std::string name;
        decoder.reader.text(name);
        Type* told;
        Object* const value = decoder.value(type, &told);
        Object* member = nullptr;
        if (what == 0x53) {
            if (Field* const field = findField(ctor->cls, name.c_str())) member = fieldObject(field, ctor->cls);
        } else {
            for (Class* at = ctor->cls; at && !member; at = at->parent) {
                needProperties(at);
                for (Property& property : at->properties) if (same(property.name, name.c_str())) { member = propertyObject(&property, ctor->cls); break; }
            }
        }
        if (!member) raise("CustomAttributeFormatException", kept(name));
        Object* const one = newObject(namedClass);
        store(&rest->items<Object*>()[n], one);
        Object* const typedValue = make(told, value);
        static Method* const withTyped = constructorOf(namedClass, {KNOWN("System.Reflection", "MemberInfo"), typed});
        void* given[] = {member, withTyped ? typedValue->value() : static_cast<void*>(value)};
        invoke(withTyped ? withTyped : makeNamed, one->value(), given, nullptr);
    }
}

} // namespace clr
