#include "types.h"
#include "standin.h"

#include <algorithm>
#include <cstdarg>
#include <cstdlib>

#include "core.h"
#include "runtime.h"
#include "system.h"

namespace clr {

Known known;
std::recursive_mutex typeLock;
Arena typeArena;
const char* kept(const std::string& text) {
    const Guard guard(typeLock);
    return typeArena.text(text);
}
std::vector<Assembly*> assemblies;
std::vector<std::string> searchFolders;
Assembly* (*askForAssembly)(const AssemblyName& name, Assembly* asking);
void (*tellOfAssembly)(Assembly* assembly);
void (*rootStatics)(u8* at, Class* cls);
u32 threadStaticsUsed = 64;

namespace {

thread_local std::string lost;
std::unordered_multimap<u64, Class*> instances;
std::unordered_multimap<u64, Class*> arrays;
std::unordered_multimap<u64, Method*> methodInstances;
std::unordered_map<u64, std::vector<std::pair<std::pair<Class*, Method*>, Method*>>> targets;
std::vector<Class*> freeParameters[2];  // !n and !!n that belong to nobody
std::vector<Class*> allClasses;

template <class T> T* near() { return new (takeNear(sizeof(T), alignof(T))) T(); }

} // namespace

Class* newClass() {
    Class* const cls = near<Class>();
    cls->type.cls = cls->byref.cls = cls;
    cls->byref.byref = true;
    allClasses.push_back(cls);
    return cls;
}

namespace {

void setElement(Class* cls, El el) { cls->type.el = cls->byref.el = el; }

template <class T> T* lose(const char* pattern, ...) __attribute__((format(printf, 1, 2)));
template <class T> T* lose(const char* pattern, ...) {
    char text[512];
    va_list all;
    va_start(all, pattern);
    vsnprintf(text, sizeof(text), pattern, all);
    va_end(all);
    lost = text;
    return nullptr;
}

u64 hashOf(const void* first, const std::vector<Type*>& arguments) {
    u64 hash = mix(first, 7);
    for (const Type* type : arguments) hash = mix(type, hash);
    return hash;
}

bool sameArguments(const Span<Type*>& a, const std::vector<Type*>& b) { return a.count == b.size() && std::equal(a.begin(), a.end(), b.begin()); }

Class* freeParameter(bool ofMethod, u32 number) {
    auto& all = freeParameters[ofMethod];
    while (all.size() <= number) {
        Class* const cls = newClass();
        cls->image = known.corlib ? known.corlib->image : nullptr;
        cls->name = typeArena.text(format(ofMethod ? "!!%u" : "!%u", u32(all.size())));
        cls->number = u32(all.size());
        cls->open = true;
        setElement(cls, ofMethod ? El::MVar : El::Var);
        all.push_back(cls);
    }
    return all[number];
}

// The parameters a type or a method was declared with.
Span<Type*> parametersOf(Image* image, u32 token, Class* cls, Method* method) {
    const u32 owner = encode(Coded::TypeOrMethodDef, token);
    std::vector<Type*> all;
    for (u32 row = image->find(GENERIC_PARAM, column::GENERIC_OWNER, owner); row && row <= image->rows[GENERIC_PARAM]; row++) {
        if (image->get(GENERIC_PARAM, row, column::GENERIC_OWNER) != owner) break;
        Class* const parameter = newClass();
        parameter->image = image;
        parameter->token = GENERIC_PARAM << 24 | row;
        parameter->name = image->text(GENERIC_PARAM, row, column::GENERIC_NAME);
        parameter->number = image->get(GENERIC_PARAM, row, column::GENERIC_NUMBER);
        parameter->constraintFlags = u16(image->get(GENERIC_PARAM, row, column::GENERIC_FLAGS));
        parameter->outer = cls;
        parameter->ofMethod = method;
        parameter->open = true;
        parameter->flags = 1;
        setElement(parameter, method ? El::MVar : El::Var);
        all.push_back(&parameter->type);
    }
    return typeArena.copy(all);
}

void readConstraints(Class* parameter) {
    if (parameter->hasFields) return;
    parameter->hasFields = true;
    Image* const image = parameter->image;
    const u32 own = parameter->token & 0xFFFFFF;
    if (!own) return;
    Context context;
    if (parameter->ofMethod) context = contextOf(parameter->ofMethod);
    else context = contextOf(parameter->outer);
    std::vector<Class*> all;
    for (u32 row = image->find(GENERIC_PARAM_CONSTRAINT, 0, own); row && row <= image->rows[GENERIC_PARAM_CONSTRAINT]; row++) {
        if (image->get(GENERIC_PARAM_CONSTRAINT, row, 0) != own) break;
        if (Class* const cls = classFromToken(image, decode(Coded::TypeDefOrRef, image->get(GENERIC_PARAM_CONSTRAINT, row, 1)), context)) all.push_back(cls);
    }
    parameter->constraints = typeArena.copy(all);
    parameter->parent = known.object;
    for (Class* const cls : all) if (!cls->isInterface()) parameter->parent = cls;
}

struct Primitive { const char* name; El el; u8 size; };
const Primitive primitives[] = {
    {"Void", El::Void, 1}, {"Boolean", El::Bool, 1}, {"Char", El::Char, 2}, {"SByte", El::I1, 1}, {"Byte", El::U1, 1}, {"Int16", El::I2, 2},
    {"UInt16", El::U2, 2}, {"Int32", El::I4, 4}, {"UInt32", El::U4, 4}, {"Int64", El::I8, 8}, {"UInt64", El::U8, 8}, {"Single", El::R4, 4},
    {"Double", El::R8, 8}, {"IntPtr", El::I, sizeof(void*)}, {"UIntPtr", El::U, sizeof(void*)}, {"TypedReference", El::TypedRef, 0},
};

} // namespace

u32 primitiveSize(El el) {
    for (const Primitive& primitive : primitives) if (primitive.el == el) return primitive.size;
    return 0;
}

namespace {

void addPointer(std::vector<u32>& words, u32 offset) { words.push_back(offset / u32(sizeof(void*))); }

Pointers pack(std::vector<u32>& words) {
    Pointers out;
    std::vector<u32> more;
    for (const u32 word : words) {
        if (word < 64) out.bits |= 1ull << word; else more.push_back(word);
    }
    out.more = typeArena.copy(more);
    return out;
}

void collectPointers(std::vector<u32>& words, Type* type, u32 offset) {
    if (type->byref) return;
    if (isReference(type)) return addPointer(words, offset);
    if (type->cls->valueType && needLayout(type->cls)) eachPointer(type->cls->pointers, [&](u32 word) { words.push_back(offset / u32(sizeof(void*)) + word - 2); });   // 2: the words of the header
}

bool layFieldsOut(Class* cls) {
    const u32 layout = cls->flags & flag::LAYOUT_MASK;
    u32 packing = 0, explicitSize = 0;
    Image* const image = cls->image;
    if (const u32 row = cls->token ? image->find(CLASS_LAYOUT, column::LAYOUT_PARENT, cls->token & 0xFFFFFF) : 0) {
        packing = image->get(CLASS_LAYOUT, row, column::LAYOUT_PACKING);
        explicitSize = image->get(CLASS_LAYOUT, row, column::LAYOUT_SIZE);
    }
    Class* const parent = cls->parent;
    if (parent && !needLayout(parent)) return fail(cls, "its parent %s cannot be used: %s", nameOf(parent).c_str(), parent->failure);
    u32 at = parent ? parent->size : HEADER, size = at + explicitSize, align = parent ? parent->align : 1;
    std::vector<u32> words;
    if (parent && parent != known.valueType) eachPointer(parent->pointers, [&](u32 word) { words.push_back(word); });
    bool blittable = parent ? parent->blittable : true;
    if (!layout && cls->fields.count && !(cls == known.valueType)) blittable = false;
    // References come first in classes that leave the order to us; Unity reads a List as it was written.
    const bool grouped = !layout && !cls->valueType &&
        !(image == (known.corlib ? known.corlib->image : image) && same(cls->space, "System.Collections.Generic") && same(cls->name, "List`1"));
    u32 told = 0;                       // what the fields take, one by one
    bool untold = false;
    const auto place = [&](Field& field) {
        u32 fieldAlign = 1;
        const u32 fieldSize = sizeOf(field.type, &fieldAlign);
        told += fieldSize;
        if (!field.type->byref && !isReference(field.type) && field.type->cls->untold) untold = true;
        if (field.type->cls->failure) return fail(cls, "its field %s cannot be used: %s", field.name, field.type->cls->failure);
        if (packing) fieldAlign = std::min(fieldAlign, packing);
        const bool holds = isReference(field.type) || (!field.type->byref && field.type->cls->valueType && field.type->cls->hasPointers);
        if (holds) fieldAlign = std::max(fieldAlign, u32(sizeof(void*)));
        align = std::max(align, fieldAlign);
        if (layout == flag::EXPLICIT) {
            const u32 row = image->find(FIELD_LAYOUT, 1, field.token & 0xFFFFFF);
            field.offset = (row ? image->get(FIELD_LAYOUT, row, 0) : 0) + HEADER;
            if (holds && field.offset % sizeof(void*)) return fail(cls, "its field %s holds a reference in an odd place", field.name);
            at = std::max(at, field.offset + fieldSize);
        } else {
            field.offset = u32(alignUp(at, fieldAlign));
            at = field.offset + fieldSize;
        }
        if (field.type->byref || isReference(field.type) || !field.type->cls->blittable) blittable = false;
        collectPointers(words, field.type, field.offset);
        return true;
    };
    if (layout == flag::EXPLICIT) at = 0;
    for (int pass = 0; pass < (grouped ? 2 : 1); pass++) {
        for (Field& field : cls->fields) {
            if (field.isStatic()) continue;
            if (grouped) {
                if (field.type->cls->valueType && !field.type->byref) needLayout(field.type->cls);
                const bool holds = isReference(field.type) || (!field.type->byref && field.type->cls->valueType && field.type->cls->hasPointers);
                if (holds == (pass == 1)) continue;
            }
            if (!place(field)) return false;
        }
        size = std::max(size, at);
        if (!(layout == flag::EXPLICIT && explicitSize)) size = u32(alignUp(size, align));
    }
    if (cls->valueType && size == HEADER && cls != known.valueType && cls != known.enumeration) size = HEADER + 1;
    if (cls->valueType && size > 0x100000) return fail(cls, "it is larger than a megabyte");
    std::sort(words.begin(), words.end());
    words.erase(std::unique(words.begin(), words.end()), words.end());
    if (known.core && known.corlib && image == known.corlib->image && same(cls->name, "RawArrayData")) {
        for (Field& field : cls->fields) {
            if (same(field.name, "Length")) field.offset = ARRAY_LENGTH;
            else if (same(field.name, "Padding")) field.offset = ARRAY_LENGTH + 4;
            else if (same(field.name, "Data")) field.offset = ARRAY_DATA;
        }
        size = ARRAY_DATA + 8;
    }
    cls->pointers = pack(words);
    cls->hasPointers = cls->pointers.any();
    cls->size = size;
    cls->align = align;
    cls->blittable = blittable && cls != known.string;
    cls->untold = cls->valueType && (untold || explicitSize > told);
    if (cls->enumType && cls->element) cls->blittable = cls->element->blittable;
    // The table of ephemerons is looked after by the collector itself.
    if (image == (known.corlib ? known.corlib->image : nullptr) && same(cls->name, "Ephemeron")) { cls->pointers = {}; cls->hasPointers = false; }
    return true;
}

bool layStaticsOut(Class* cls) {
    u32 at = 0;
    std::vector<u32> words;
    for (Field& field : cls->fields) {
        if (!field.isStatic() || field.isLiteral()) continue;
        u32 align = 1;
        const u32 size = sizeOf(field.type, &align);
        if (field.type->cls->failure) return fail(cls, "its field %s cannot be used: %s", field.name, field.type->cls->failure);
        if (hasAttribute(cls->image, field.token, "System", "ThreadStaticAttribute")) {
            field.perThread = true;
            field.offset = u32(alignUp(threadStaticsUsed, std::max(align, u32(sizeof(void*)))));
            threadStaticsUsed = field.offset + size;
            if (threadStaticsUsed > THREAD_STATICS) return fail(cls, "there are too many fields of threads");
            continue;
        }
        if (field.type->cls->hasPointers || isReference(field.type)) align = std::max(align, u32(sizeof(void*)));
        field.offset = u32(alignUp(at, align));
        at = field.offset + size;
        collectPointers(words, field.type, field.offset);
    }
    cls->staticSize = at;
    std::sort(words.begin(), words.end());
    cls->staticPointers = pack(words);
    return true;
}

Method* newMethod(Class* cls, u32 row) {
    Image* const image = cls->image;
    Method* const method = near<Method>();
    method->cls = cls;
    method->token = METHOD_DEF << 24 | row;
    method->name = image->text(METHOD_DEF, row, column::METHOD_NAME);
    method->rva = image->get(METHOD_DEF, row, column::METHOD_RVA);
    method->impl = u16(image->get(METHOD_DEF, row, column::METHOD_IMPL_FLAGS));
    method->flags = u16(image->get(METHOD_DEF, row, column::METHOD_FLAGS));
    if (*image->blob(METHOD_DEF, row, column::METHOD_SIGNATURE).data & 0x10) method->arguments = parametersOf(image, method->token, cls, method);
    if (method->impl & flag::NO_INLINING) method->noInline = true;
    return method;
}

Special specialOf(Class* cls, Method* method) {
    if (!cls->delegate || !(method->impl & flag::CODE_RUNTIME)) return Special::None;
    if (same(method->name, ".ctor")) return Special::DelegateCtor;
    if (same(method->name, "Invoke")) return Special::DelegateInvoke;
    if (same(method->name, "BeginInvoke")) return Special::DelegateBegin;
    if (same(method->name, "EndInvoke")) return Special::DelegateEnd;
    return Special::None;
}

Method* arrayMethod(Class* cls, const char* name, Special special, Type* ret, std::vector<Type*> params) {
    Method* const method = near<Method>();
    method->cls = cls;
    method->name = name;
    method->special = special;
    method->flags = flag::PUBLIC | (special == Special::ArrayCtor ? flag::SPECIAL_NAME : 0);
    method->impl = flag::CODE_RUNTIME;
    method->sig = typeArena.make<Sig>();
    method->sig->ret = ret;
    method->sig->hasThis = true;
    method->sig->params = typeArena.copy(params);
    return method;
}

// What arrays of one dimension have on top of System.Array.
bool isArrayInterface(const Class* cls) {
    const Class* const definition = cls->definition;
    if (!definition || !known.corlib || definition->image != known.corlib->image || definition->arguments.count != 1) return false;
    for (const char* name : {"IList`1", "ICollection`1", "IEnumerable`1", "IReadOnlyList`1", "IReadOnlyCollection`1"})
        if (same(definition->name, name)) return true;
    return false;
}

El reduced(const Class* cls) {
    switch (const El el = cls->storage()) {
        case El::U1: case El::Bool: return el == El::Bool ? El::Bool : El::I1;
        case El::U2: return El::I2;
        case El::U4: return El::I4;
        case El::U8: case El::I: case El::U: return El::I8;
        default: return el;
    }
}

bool elementAssignable(Class* from, Class* to) {
    if (from == to) return true;
    if (from->isReference() && to->isReference()) return assignable(from, to);
    if (from->type.el == El::Ptr || to->type.el == El::Ptr) return from->type.el == to->type.el;
    const El a = reduced(from), b = reduced(to);
    return a == b && a != El::Struct && a != El::Inst && a != El::Var && a != El::MVar;
}

bool variantMatch(Class* from, Class* to) {
    if (!from->definition || from->definition != to->definition) return false;
    for (u32 n = 0; n < from->arguments.count; n++) {
        Class *a = from->arguments[n]->cls, *b = to->arguments[n]->cls;
        if (a == b) continue;
        const u16 variance = to->definition->arguments[n]->cls->constraintFlags & 3;
        if (!variance || !a->isReference() || !b->isReference()) return false;
        if (variance == 1 ? !assignable(a, b) : !assignable(b, a)) return false;
    }
    return true;
}

} // namespace

void markSpecial(Class* cls, Method* method) { method->special = specialOf(cls, method); }

const char* missing() { return lost.c_str(); }

bool fail(Class* cls, const char* pattern, ...) {
    char text[512];
    va_list all;
    va_start(all, pattern);
    vsnprintf(text, sizeof(text), pattern, all);
    va_end(all);
    if (!cls->failure) cls->failure = typeArena.text(text);
    lost = nameOf(cls) + ": " + cls->failure;
    return false;
}

static u8* nearAt;
size_t nearUsed() { return nearAt ? size_t(nearAt - sys::nearStart()) : 0; }
void* takeNear(size_t size, size_t align) {
    const Guard guard(typeLock);
    static u8* ready;
    u8*& at = nearAt;
    at = reinterpret_cast<u8*>(alignUp(uintptr_t(at ? at : sys::nearStart()), align));
    u8* const place = at;
    at += size;
    if (at > ready) {
        u8* const from = ready ? ready : sys::nearStart();
        const size_t more = alignUp(size_t(at - from), 1 << 20);
        if (from + more > sys::nearEnd() || !sys::commit(from, more)) fatal("no memory left for types");
        ready = from + more;
    }
    return place;
}

// ---- Assemblies

static std::atomic<u64> copiedBytes, fromFileBytes;
u64 assemblyBytesCopied() { return copiedBytes.load(std::memory_order_relaxed); }
u64 assemblyBytesFromFiles() { return fromFileBytes.load(std::memory_order_relaxed); }

Image* openImage(const u8* data, size_t size, bool copy, const char* path, std::string* why) {
    // A player often reads a file itself and hands over its bytes, to be copied once more. Where the file
    // still holds the very same, it serves instead, and takes no memory of its own.
    const u8* file = nullptr;
    if (copy && path && *path) {
        size_t length = 0;
        const u8* const mapped = sys::mapFile(path, &length);
        if (mapped && length == size && !memcmp(mapped, data, size)) file = mapped;
        else if (mapped) sys::unmapFile(mapped, length);
    }
    u8* own = nullptr;
    if (file) {
        data = file;
    } else if (copy) {
        own = static_cast<u8*>(malloc(size));
        memcpy(own, data, size);
        data = own;
    }
    auto* const image = new Image();
    image->path = path ? path : "";
    image->copied = own;
    if (image->open(data, size, why)) {
        if (own) copiedBytes += size;
        if (file) fromFileBytes += size;
        return image;
    }
    free(own);
    if (file) sys::unmapFile(file, size);
    delete image;
    return nullptr;
}

Image* openImage(const char* path, std::string* why) {
    size_t size = 0;
    const u8* const data = sys::mapFile(path, &size);
    if (!data) {
        if (why) *why = format("%s cannot be read", path);
        return nullptr;
    }
    return openImage(data, size, false, path, why);
}

Assembly* loadedAssembly(std::string_view name) {
    const Guard guard(typeLock);
    for (Assembly* const assembly : assemblies) {
        const std::string& own = assembly->name.name;
        if (own.size() == name.size() && std::equal(own.begin(), own.end(), name.begin(), [](char a, char b) { return tolower(a) == tolower(b); })) return assembly;
    }
    return nullptr;
}

namespace {

// Under the lock. [added] is set for one that was not there before.
Assembly* addAssembly(Image* image, bool& added) {
    if (image->assembly) return image->assembly;
    if (!image->rows[ASSEMBLY]) return nullptr;
    auto* const assembly = new Assembly();
    assembly->image = image;
    image->assembly = assembly;
    assembly->name.name = image->name;
    assembly->name.culture = image->text(ASSEMBLY, 1, column::ASSEMBLY_CULTURE);
    for (int n = 0; n < 4; n++) assembly->name.version[n] = u16(image->get(ASSEMBLY, 1, column::ASSEMBLY_MAJOR + n));
    assembly->name.flags = image->get(ASSEMBLY, 1, column::ASSEMBLY_FLAGS);
    const Blob key = image->blob(ASSEMBLY, 1, column::ASSEMBLY_KEY);
    if (key.size) {
        u8 digest[20];
        sys::sha1(key.data, key.size, digest);
        for (int n = 0; n < 8; n++) assembly->name.token[n] = digest[19 - n];
        assembly->name.hasToken = true;
        // The key of the standard itself stands for another one.
        if (key.size == 16) memcpy(assembly->name.token, "\xb7\x7a\x5c\x56\x19\x34\xe0\x89", 8);
    }
    const size_t slash = image->path.find_last_of("/\\");
    assembly->folder = slash == std::string::npos ? "" : image->path.substr(0, slash + 1);
    assembly->references.resize(image->rows[ASSEMBLY_REF] + 1);
    for (u32 row = 1; row <= image->rows[EXPORTED_TYPE]; row++) {
        const char* const space = image->text(EXPORTED_TYPE, row, column::EXPORTED_SPACE);
        const char* const name = image->text(EXPORTED_TYPE, row, column::EXPORTED_NAME);
        std::string key(space);
        key += '\1';
        key += name;
        image->exported[typeArena.text(key)] = row;
    }
    assemblies.push_back(assembly);
    added = true;
    return assembly;
}

} // namespace

Assembly* loadAssembly(Image* image) {
    bool added = false;
    Assembly* assembly;
    {
        const Guard guard(typeLock);
        assembly = addAssembly(image, added);
    }
    // Outside of the lock: who listens runs code that compiles.
    if (added && tellOfAssembly) tellOfAssembly(assembly);
    return assembly;
}

Assembly* loadAssembly(const char* path, std::string* why) {
    std::unique_lock guard(typeLock);
    for (Assembly* const assembly : assemblies) if (assembly->image->path == path) return assembly;
    Image* const image = openImage(path, why);
    if (!image) return nullptr;
    if (Assembly* const already = loadedAssembly(image->name)) {
        delete image;
        return already;
    }
    bool added = false;
    Assembly* const assembly = addAssembly(image, added);
    guard.unlock();
    if (added && tellOfAssembly) tellOfAssembly(assembly);
    return assembly;
}

Assembly* findAssembly(const AssemblyName& name, Assembly* asking) {
    if (Assembly* const loaded = loadedAssembly(name.name)) return loaded;
    std::vector<std::string> folders;
    if (asking && !asking->folder.empty()) folders.push_back(asking->folder);
    folders.insert(folders.end(), searchFolders.begin(), searchFolders.end());
    for (const std::string& folder : folders) {
        for (const char* ending : {".dll", ".exe"}) {
            const std::string path = folder + (folder.empty() || folder.back() == '/' || folder.back() == '\\' ? "" : "/") + name.name + ending;
            if (!sys::exists(path.c_str())) continue;
            if (Assembly* const assembly = loadAssembly(path.c_str(), &lost)) return assembly;
        }
    }
    return askForAssembly ? askForAssembly(name, asking) : nullptr;
}

Assembly* referencedAssembly(Image* image, u32 row) {
    Assembly* const own = image->assembly;
    if (own && row < own->references.size() && own->references[row]) return own->references[row];
    AssemblyName name;
    name.name = image->text(ASSEMBLY_REF, row, column::REF_NAME);
    name.culture = image->text(ASSEMBLY_REF, row, column::REF_CULTURE);
    for (int n = 0; n < 4; n++) name.version[n] = u16(image->get(ASSEMBLY_REF, row, column::REF_MAJOR + n));
    const Blob key = image->blob(ASSEMBLY_REF, row, column::REF_KEY);
    if (key.size == 8) {
        memcpy(name.token, key.data, 8);
        name.hasToken = true;
    }
    Assembly* const found = findAssembly(name, own);
    if (!found) return lose<Assembly>("the assembly %s is not there", name.name.c_str());
    if (own) own->references[row] = found;
    return found;
}

// ---- Types

Class* classFromDefinition(Image* image, u32 row) {
    if (!row || row >= image->types.size()) return lose<Class>("a type that is not in %s", image->name.c_str());
    const Guard guard(typeLock);
    if (Class* const cls = image->types[row]) return cls;
    Class* const outer = image->nestedIn[row] ? classFromDefinition(image, image->nestedIn[row]) : nullptr;
    if (Class* const cls = image->types[row]) return cls;
    Class* const cls = newClass();
    cls->image = image;
    cls->token = TYPE_DEF << 24 | row;
    cls->name = image->text(TYPE_DEF, row, column::TYPE_NAME);
    cls->space = image->text(TYPE_DEF, row, column::TYPE_SPACE);
    cls->flags = image->get(TYPE_DEF, row, column::TYPE_FLAGS);
    cls->outer = outer;
    setElement(cls, El::Class);
    image->types[row] = cls;
    cls->arguments = parametersOf(image, cls->token, cls, nullptr);
    cls->open = cls->arguments.count != 0;
    const bool corlib = !known.corlib || image == known.corlib->image;
    const u32 parent = decode(Coded::TypeDefOrRef, image->get(TYPE_DEF, row, column::TYPE_EXTENDS));
    if (parent & 0xFFFFFF) {
        cls->parent = classFromToken(image, parent, {cls->arguments, {}});
        if (!cls->parent) {
            fail(cls, "its parent is missing: %s", std::string(lost).c_str());
            cls->parent = known.object;
        }
        const Class* const up = cls->parent;
        if (up && up->image == (known.corlib ? known.corlib->image : image) && same(up->space, "System")) {
            cls->enumType = same(up->name, "Enum");
            cls->valueType = cls->enumType || (same(up->name, "ValueType") && !(corlib && same(cls->name, "Enum") && same(cls->space, "System")));
            cls->delegate = same(up->name, "MulticastDelegate");
        }
    }
    if (cls->valueType) setElement(cls, El::Struct);
    if (corlib && same(cls->space, "System") && !outer) {
        if (cls->valueType) for (const Primitive& primitive : primitives) if (same(cls->name, primitive.name)) setElement(cls, primitive.el);
        if (same(cls->name, "Object")) setElement(cls, El::Object);
        if (same(cls->name, "String")) setElement(cls, El::String);
        cls->nullable = same(cls->name, "Nullable`1");
    }
    if (cls->enumType) needFields(cls);
    return cls;
}

Class* findNested(Class* outer, const char* name, bool ignoreCase) {
    Class* const definition = outer->definition ? outer->definition : outer;
    Image* const image = definition->image;
    const u32 row = definition->token & 0xFFFFFF;
    if (definition->token >> 24 != TYPE_DEF) return nullptr;
    for (u32 n = 1; n <= image->rows[NESTED_CLASS]; n++) {
        const u32 inner = image->get(NESTED_CLASS, n, 0);
        if (image->get(NESTED_CLASS, n, 1) != row) continue;
        const char* const own = image->text(TYPE_DEF, inner, column::TYPE_NAME);
        if (ignoreCase ? !strcasecmp(own, name) : same(own, name)) return classFromDefinition(image, inner);
    }
    return nullptr;
}

Class* findClass(Image* image, const char* space, const char* name, bool ignoreCase) {
    // Types inside of others are asked for with a slash.
    if (const char* const slash = strchr(name, '/')) {
        Class* outer = findClass(image, space, std::string(name, slash).c_str(), ignoreCase);
        return outer ? findNested(outer, slash + 1, ignoreCase) : nullptr;
    }
    if (ignoreCase) {
        for (u32 row = 1; row <= image->rows[TYPE_DEF]; row++) {
            if (image->nestedIn[row] || strcasecmp(image->text(TYPE_DEF, row, column::TYPE_NAME), name)) continue;
            if (!strcasecmp(image->text(TYPE_DEF, row, column::TYPE_SPACE), space)) return classFromDefinition(image, row);
        }
        return nullptr;
    }
    const auto found = image->byName.find(name);
    if (found != image->byName.end()) {
        for (const u32 row : found->second)
            if (!image->nestedIn[row] && same(image->text(TYPE_DEF, row, column::TYPE_SPACE), space)) return classFromDefinition(image, row);
    }
    if (image->exported.empty()) return nullptr;
    const std::string key = std::string(space) + '\1' + name;
    const auto moved = image->exported.find(key);
    if (moved == image->exported.end()) return nullptr;
    const u32 where = decode(Coded::Implementation, image->get(EXPORTED_TYPE, moved->second, column::EXPORTED_WHERE));
    if (where >> 24 != ASSEMBLY_REF) return nullptr;
    Assembly* const to = referencedAssembly(image, where & 0xFFFFFF);
    return to && to->image != image ? findClass(to->image, space, name) : nullptr;
}

Class* findKnown(const char* space, const char* name) {
    Class* const cls = findClass(known.corlib->image, space, name);
    if (cls || !known.mono2 || !same(space, "System.Reflection")) return cls;
    // The library of old players names the classes of reflection otherwise.
    static const char* const NAMES[][2] = {
        {"RuntimeMethodInfo", "MonoMethod"}, {"RuntimeConstructorInfo", "MonoCMethod"}, {"RuntimeFieldInfo", "MonoField"}, {"RuntimePropertyInfo", "MonoProperty"},
        {"RuntimeEventInfo", "MonoEvent"}, {"RuntimeAssembly", "Assembly"}, {"RuntimeModule", "Module"}, {"RuntimeParameterInfo", "ParameterInfo"},
        {"RuntimeLocalVariableInfo", "LocalVariableInfo"}, {"RuntimeExceptionHandlingClause", "ExceptionHandlingClause"},
    };
    for (const auto& [newer, older] : NAMES) if (same(name, newer)) return findClass(known.corlib->image, space, older);
    return nullptr;
}

static Class* classFromReference(Image* image, u32 row) {
    if (!row || row >= image->refs.size()) return lose<Class>("a type that is not in %s", image->name.c_str());
    const Guard guard(typeLock);
    if (Class* const cls = image->refs[row]) return cls;
    const char* const name = image->text(TYPE_REF, row, column::TYPE_REF_NAME);
    const char* const space = image->text(TYPE_REF, row, column::TYPE_REF_SPACE);
    const u32 scope = decode(Coded::ResolutionScope, image->get(TYPE_REF, row, column::TYPE_REF_SCOPE));
    Class* found = nullptr;
    switch (scope >> 24) {
        case TYPE_REF: {
            Class* const outer = classFromReference(image, scope & 0xFFFFFF);
            if (!outer) return nullptr;
            found = findNested(outer, name);
            break;
        }
        case ASSEMBLY_REF: {
            Assembly* const assembly = referencedAssembly(image, scope & 0xFFFFFF);
            if (!assembly) return nullptr;
            found = findClass(assembly->image, space, name);
            break;
        }
        default: found = findClass(image, space, name);
    }
    if (!found) return lose<Class>("the type %s%s%s that %s needs is not there", space, *space ? "." : "", name, image->name.c_str());
    return image->refs[row] = found;
}

Class* classFromToken(Image* image, u32 token, const Context& context) {
    const u32 row = token & 0xFFFFFF;
    switch (token >> 24) {
        case TYPE_DEF: return classFromDefinition(image, row);
        case TYPE_REF: return classFromReference(image, row);
        case TYPE_SPEC: {
            if (!row || row > image->rows[TYPE_SPEC]) break;
            const Guard guard(typeLock);
            const Blob blob = image->blob(TYPE_SPEC, row, 0);
            Reader reader{blob.data, blob.data + blob.size};
            Type* const type = readType(image, reader, context);
            return type ? type->cls : nullptr;
        }
        default: break;
    }
    return lose<Class>("a type that is not in %s", image->name.c_str());
}

Type* readType(Image* image, Reader& reader, const Context& context) {
    const El el = El(reader.byte());
    switch (el) {
        case El::Void: return &known.voidType->type;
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
        case El::I: return &known.i->type;
        case El::U: return &known.u->type;
        case El::String: return &known.string->type;
        case El::Object: return &known.object->type;
        case El::TypedRef: return &known.typedRef->type;
        case El::Struct: case El::Class: {
            Class* const cls = classFromToken(image, reader.typeToken());
            return cls ? &cls->type : nullptr;
        }
        case El::ByRef: {
            Type* const to = readType(image, reader, context);
            return to ? &to->cls->byref : nullptr;
        }
        case El::Ptr: {
            Type* const to = readType(image, reader, context);
            return to ? &pointerTo(to)->type : nullptr;
        }
        case El::Pinned: return readType(image, reader, context);
        case El::ModReq: case El::ModOpt: reader.number(); return readType(image, reader, context);
        case El::SzArray: {
            Type* const of = readType(image, reader, context);
            return of ? &arrayOf(of->cls)->type : nullptr;
        }
        case El::Array: {
            Type* const of = readType(image, reader, context);
            const u32 rank = reader.number();
            for (u32 n = reader.number(); n; n--) reader.number();
            for (u32 n = reader.number(); n; n--) reader.signedNumber();
            return of ? &arrayOf(of->cls, rank)->type : nullptr;
        }
        case El::Var: case El::MVar: {
            const u32 number = reader.number();
            const Span<Type*>& from = el == El::Var ? context.cls : context.method;
            return number < from.count ? from[number] : &freeParameter(el == El::MVar, number)->type;
        }
        case El::Inst: {
            Type* const definition = readType(image, reader, {});
            std::vector<Type*> arguments;
            bool good = definition;
            for (u32 n = reader.number(); n; n--) {
                Type* const argument = readType(image, reader, context);
                good &= argument != nullptr;
                arguments.push_back(argument);
            }
            if (!good) return nullptr;
            Class* const cls = instantiate(definition->cls, arguments);
            return cls ? &cls->type : nullptr;
        }
        case El::FnPtr: {
            Sig* const sig = readSignature(image, reader, context);
            return sig ? &functionPointer(sig)->type : nullptr;
        }
        default: return lose<Type>("%s has a signature nobody can read (%d)", image->name.c_str(), int(el));
    }
}

Sig* readSignature(Image* image, Reader& reader, const Context& context, Arena& into) {
    Sig* const sig = into.make<Sig>();
    sig->convention = reader.byte();
    sig->hasThis = sig->convention & 0x20;
    sig->explicitThis = sig->convention & 0x40;
    sig->varargs = (sig->convention & 15) == 5;
    if (sig->convention & 0x10) sig->generic = reader.number();
    const u32 count = reader.number();
    sig->ret = readType(image, reader, context);
    if (!sig->ret) return nullptr;
    std::vector<Type*> params;
    sig->fixed = count;
    for (u32 n = 0; n < count; n++) {
        if (El(reader.peek()) == El::Sentinel) { reader.byte(); sig->fixed = n; }
        params.push_back(readType(image, reader, context));
        if (!params.back()) return nullptr;
    }
    sig->params = into.copy(params);
    return sig;
}

Class* arrayOf(Class* element) {
    if (Class* const made = element->arrayOf.load(std::memory_order_acquire)) return made;
    const Guard guard(typeLock);
    if (Class* const made = element->arrayOf) return made;
    Class* const cls = newClass();
    cls->image = element->image;
    cls->name = typeArena.text(std::string(element->name) + "[]");
    cls->space = element->space;
    cls->flags = 0x2101;  // public, sealed, can be written out
    cls->parent = known.array;
    cls->element = element;
    cls->rank = 1;
    cls->open = element->open;
    setElement(cls, El::SzArray);
    element->arrayOf.store(cls, std::memory_order_release);
    return cls;
}

Class* arrayOf(Class* element, u32 rank) {
    const Guard guard(typeLock);
    const u64 hash = mix(element, rank);
    const auto range = arrays.equal_range(hash);
    for (auto it = range.first; it != range.second; ++it) if (it->second->element == element && it->second->rank == rank) return it->second;
    Class* const cls = newClass();
    cls->image = element->image;
    cls->name = typeArena.text(std::string(element->name) + "[" + (rank == 1 ? "*" : std::string(rank - 1, ',')) + "]");
    cls->space = element->space;
    cls->flags = 0x2101;
    cls->parent = known.array;
    cls->element = element;
    cls->rank = u8(rank);
    cls->open = element->open;
    setElement(cls, El::Array);
    arrays.emplace(hash, cls);
    return cls;
}

Class* pointerTo(Type* target) {
    Class* const element = target->cls;
    if (Class* const made = element->pointerTo.load(std::memory_order_acquire)) return made;
    const Guard guard(typeLock);
    if (Class* const made = element->pointerTo) return made;
    Class* const cls = newClass();
    cls->image = element->image;
    cls->name = typeArena.text(std::string(element->name) + "*");
    cls->space = element->space;
    cls->flags = 1;
    cls->element = element;
    cls->open = element->open;
    setElement(cls, El::Ptr);
    element->pointerTo.store(cls, std::memory_order_release);
    return cls;
}

Class* functionPointer(Sig* sig) {
    const Guard guard(typeLock);
    static std::vector<Class*> all;
    for (Class* const cls : all) if (sameSignature(static_cast<Sig*>(cls->extra), sig)) return cls;
    Class* const cls = newClass();
    cls->image = known.corlib->image;
    cls->name = "FnPtr";
    cls->flags = 1;
    cls->extra = sig;
    setElement(cls, El::FnPtr);
    all.push_back(cls);
    return cls;
}

Class* instantiate(Class* definition, const std::vector<Type*>& arguments) {
    const Guard guard(typeLock);
    // The class libraries of old players have not all that later ones have.
    if (!definition) return lose<Class>("a type is not in the class library");
    if (!definition->arguments || definition->definition) return lose<Class>("%s takes no types", nameOf(definition).c_str());
    if (definition->arguments.count != arguments.size()) return lose<Class>("%s takes %u types", nameOf(definition).c_str(), definition->arguments.count);
    if (sameArguments(definition->arguments, arguments)) return definition;
    const u64 hash = hashOf(definition, arguments);
    const auto range = instances.equal_range(hash);
    for (auto it = range.first; it != range.second; ++it)
        if (it->second->definition == definition && sameArguments(it->second->arguments, arguments)) return it->second;
    Class* const cls = newClass();
    cls->image = definition->image;
    cls->name = definition->name;
    cls->space = definition->space;
    cls->token = definition->token;
    cls->flags = definition->flags;
    cls->outer = definition->outer;
    cls->definition = definition;
    cls->arguments = typeArena.copy(arguments);
    cls->valueType = definition->valueType;
    cls->enumType = definition->enumType;
    cls->delegate = definition->delegate;
    cls->nullable = definition->nullable;
    cls->element = definition->enumType ? definition->element : nullptr;
    cls->failure = definition->failure;
    for (Type* const type : arguments) cls->open |= type->cls->open;
    setElement(cls, El::Inst);
    instances.emplace(hash, cls);
    if (definition->parent) cls->parent = inflate(&definition->parent->type, contextOf(cls))->cls;
    return cls;
}

Type* inflate(Type* type, const Context& context) {
    Class* const cls = type->cls;
    if (!cls->open || context.none()) return type;
    Class* made = cls;
    switch (type->el) {
        case El::Var: if (cls->number < context.cls.count) made = context.cls[cls->number]->cls; break;
        case El::MVar: if (cls->number < context.method.count) made = context.method[cls->number]->cls; break;
        case El::SzArray: made = arrayOf(inflate(&cls->element->type, context)->cls); break;
        case El::Array: made = arrayOf(inflate(&cls->element->type, context)->cls, cls->rank); break;
        case El::Ptr: made = pointerTo(inflate(&cls->element->type, context)); break;
        default: {
            if (!cls->arguments) break;
            std::vector<Type*> arguments;
            for (Type* const argument : cls->arguments) arguments.push_back(inflate(argument, context));
            made = instantiate(cls->definition ? cls->definition : cls, arguments);
        }
    }
    return type->byref ? &made->byref : &made->type;
}

static Sig* inflate(Sig* sig, const Context& context, Arena& into = typeArena) {
    bool open = sig->ret->cls->open;
    for (const Type* type : sig->params) open |= type->cls->open;
    if (!open || context.none()) return sig;
    Sig* const made = into.make<Sig>();
    *made = *sig;
    made->ret = inflate(sig->ret, context);
    made->params = {into.array<Type*>(sig->params.count), sig->params.count};
    for (u32 n = 0; n < sig->params.count; n++) made->params[n] = inflate(sig->params[n], context);
    return made;
}

Sig* Method::readOwnSignature() {
    const Guard guard(typeLock);
    if (sig) return sig;
    Sig* made;
    if (definition) {
        made = definition->signature();
        if (made) made = inflate(made, contextOf(this));
    } else {
        const Blob blob = cls->image->blob(METHOD_DEF, token & 0xFFFFFF, column::METHOD_SIGNATURE);
        Reader reader{blob.data, blob.data + blob.size};
        made = readSignature(cls->image, reader, contextOf(this));
    }
    if (!made) {
        // Whoever asks gets something to work with; calling it is refused by the compiler.
        const std::string why = lost;
        made = typeArena.make<Sig>();
        made->ret = &known.voidType->type;
        made->hasThis = !isStatic();
        made->convention = 0xFF;
        note("%s::%s cannot be called: %s", nameOf(cls).c_str(), name, why.c_str());
    }
    return sig = made;
}

// ---- What is in a type

bool needFields(Class* cls) {
    if (cls->hasFields) return true;
    const Guard guard(typeLock);
    if (cls->hasFields) return true;
    if (cls->type.el == El::Var || cls->type.el == El::MVar) { readConstraints(cls); return true; }
    if (cls->definition) {
        Class* const definition = cls->definition;
        needFields(definition);
        Span<Field> fields{reinterpret_cast<Field*>(typeArena.take(sizeof(Field) * definition->fields.count)), definition->fields.count};
        const Context context = contextOf(cls);
        for (u32 n = 0; n < fields.count; n++) {
            Field& field = *new (&fields[n]) Field(definition->fields[n]);
            field.parent = cls;
            field.object = nullptr;
            field.type = inflate(field.type, context);
        }
        cls->fields = fields;
        if (definition->failure) fail(cls, "%s", definition->failure);
    } else if (cls->token >> 24 == TYPE_DEF) {
        Image* const image = cls->image;
        u32 first, last;
        image->range(TYPE_DEF, cls->token & 0xFFFFFF, column::TYPE_FIELDS, FIELD, first, last);
        std::vector<Field> added;
        if (known.core && known.corlib && image == known.corlib->image) core::addFields(cls, added);
        Span<Field> fields{reinterpret_cast<Field*>(typeArena.take(sizeof(Field) * (last - first + u32(added.size()) + 1))), last - first + u32(added.size())};
        for (u32 row = first; row < last; row++) {
            Field& field = *new (&fields[row - first]) Field();
            field.parent = cls;
            field.token = FIELD << 24 | row;
            field.name = image->text(FIELD, row, column::FIELD_NAME);
            field.flags = u16(image->get(FIELD, row, column::FIELD_FLAGS));
            image->fields[row] = &field;
            const Blob blob = image->blob(FIELD, row, column::FIELD_SIGNATURE);
            Reader reader{blob.data + 1, blob.data + blob.size};
            field.type = readType(image, reader, contextOf(cls));
            if (!field.type) {
                fail(cls, "its field %s has a type that is missing: %s", field.name, std::string(lost).c_str());
                field.type = &known.object->type;
            }
            if (cls->enumType && !field.isStatic()) cls->element = field.type->cls;
        }
        for (u32 n = 0; n < added.size(); n++) new (&fields[last - first + n]) Field(added[n]);
        cls->fields = fields;
    }
    cls->hasFields = true;
    return true;
}

bool needLayout(Class* cls) {
    if (cls->hasLayout) return !cls->failure;
    const Guard guard(typeLock);
    if (cls->hasLayout) return !cls->failure;
    if (cls->inLayout) return cls->valueType ? fail(cls, "it holds itself") : true;
    cls->inLayout = true;
    needFields(cls);
    bool good = !cls->failure;
    switch (cls->type.el) {
        case El::Var: case El::MVar: case El::Ptr: case El::FnPtr:
            cls->size = HEADER + sizeof(void*);
            cls->align = sizeof(void*);
            cls->blittable = cls->type.el == El::Ptr;
            break;
        case El::SzArray: case El::Array: {
            needLayout(known.array);
            cls->size = ARRAY_DATA;
            cls->align = sizeof(void*);
            cls->elementSize = isReference(&cls->element->type) ? u32(sizeof(void*)) : sizeOf(&cls->element->type);
            if (cls->element->failure) good = fail(cls, "%s", cls->element->failure);
            cls->hasPointers = isReference(&cls->element->type) || cls->element->hasPointers;
            break;
        }
        default:
            if (const u32 size = primitiveSize(cls->type.el)) {
                if (cls->parent) needLayout(cls->parent);
                cls->size = HEADER + size;
                cls->align = size;
                cls->blittable = cls->type.el != El::Bool && cls->type.el != El::Char;
                for (Field& field : cls->fields) if (!field.isStatic()) field.offset = HEADER;
            } else {
                good = good && layFieldsOut(cls);
            }
    }
    cls->inLayout = false;
    cls->hasLayout = true;
    if (good) good = layStaticsOut(cls);
    return good;
}

bool needMethods(Class* cls) {
    if (cls->hasMethods) return true;
    const Guard guard(typeLock);
    if (cls->hasMethods) return true;
    if (cls->definition) {
        Class* const definition = cls->definition;
        needMethods(definition);
        cls->methods = {typeArena.array<Method*>(definition->methods.count), definition->methods.count};
        for (u32 n = 0; n < cls->methods.count; n++) {
            Method* const from = definition->methods[n];
            Method* const method = near<Method>();
            method->cls = cls;
            method->name = from->name;
            method->token = from->token;
            method->rva = from->rva;
            method->flags = from->flags;
            method->impl = from->impl;
            method->special = from->special;
            method->noInline = from->noInline;
            method->definition = from;
            method->arguments = from->arguments;
            cls->methods[n] = method;
            if (from == definition->cctor) cls->cctor = method;
        }
    } else if (cls->type.el == El::SzArray || cls->type.el == El::Array) {
        Type* const number = &known.i4->type;
        const std::vector<Type*> index(cls->rank, number);
        std::vector<Type*> set = index, twice(size_t(cls->rank) * 2, number);
        set.push_back(&cls->element->type);
        std::vector<Method*> all{arrayMethod(cls, ".ctor", Special::ArrayCtor, &known.voidType->type, index)};
        if (cls->type.el == El::Array) all.push_back(arrayMethod(cls, ".ctor", Special::ArrayCtor, &known.voidType->type, twice));
        // An array of arrays can be made with the lengths of the inner ones as well.
        std::vector<Type*> lengths = index;
        for (const Class* inner = cls->element; cls->type.el == El::SzArray && inner->type.el == El::SzArray; inner = inner->element) {
            lengths.push_back(number);
            all.push_back(arrayMethod(cls, ".ctor", Special::ArrayCtor, &known.voidType->type, lengths));
        }
        all.push_back(arrayMethod(cls, "Set", Special::ArraySet, &known.voidType->type, set));
        all.push_back(arrayMethod(cls, "Address", Special::ArrayAddress, &cls->element->byref, index));
        all.push_back(arrayMethod(cls, "Get", Special::ArrayGet, &cls->element->type, index));
        cls->methods = typeArena.copy(all);
    } else if (cls->token >> 24 == TYPE_DEF) {
        Image* const image = cls->image;
        u32 first, last;
        image->range(TYPE_DEF, cls->token & 0xFFFFFF, column::TYPE_METHODS, METHOD_DEF, first, last);
        cls->methods = {typeArena.array<Method*>(last - first), last - first};
        for (u32 row = first; row < last; row++) {
            Method* const method = newMethod(cls, row);
            method->special = specialOf(cls, method);
            cls->methods[row - first] = image->methods[row] = method;
            if (method->isCctor()) cls->cctor = method;
        }
        // This one is done by us, see written.cpp.
        if (image == (known.corlib ? known.corlib->image : nullptr) && same(cls->name, "AnonHostModuleHolder") && cls->cctor) {
            cls->cctor->rva = 0;
            cls->cctor->impl |= flag::INTERNAL_CALL;
        }
        // Of the library of .NET, what is ours to do is an internal call from here on, whatever it was.
        if (known.core && known.corlib && image == known.corlib->image) for (Method* const method : cls->methods) {
            if (!core::owns(cls, method)) continue;
            method->rva = 0;
            method->flags &= u16(~flag::PINVOKE);
            method->impl |= flag::INTERNAL_CALL;
        }
    }
    cls->hasMethods = true;
    return true;
}

static void addInterface(std::vector<Class*>& all, Class* cls) {
    if (std::find(all.begin(), all.end(), cls) != all.end()) return;
    needTable(cls);
    all.push_back(cls);
    for (Class* const inner : cls->interfaces) if (std::find(all.begin(), all.end(), inner) == all.end()) all.push_back(inner);
}

static bool visible(const Method* from, const Method* parent) {
    // A method nobody but its own assembly can see is not taken over by one of another.
    const u16 access = parent->flags & flag::ACCESS_MASK;
    return access != 1 && ((access != 2 && access != 3) || from->cls->image == parent->cls->image);
}

bool needTable(Class* cls) {
    if (cls->hasTable) return !cls->failure;
    const Guard guard(typeLock);
    if (cls->hasTable || cls->inTable) return !cls->failure;
    cls->inTable = true;
    needMethods(cls);
    Class* const parent = cls->parent;
    if (parent) needTable(parent);
    std::vector<Class*> supers, declared, interfaces;
    if (parent) supers.assign(parent->supers.begin(), parent->supers.end());
    supers.push_back(cls);
    cls->supers = typeArena.copy(supers);
    Image* const image = cls->image;
    const u32 own = cls->token & 0xFFFFFF;
    if (parent) interfaces.assign(parent->interfaces.begin(), parent->interfaces.end());
    if (cls->token >> 24 == TYPE_DEF && !cls->isArray()) {
        for (u32 row = image->find(INTERFACE_IMPL, 0, own); row && row <= image->rows[INTERFACE_IMPL] && image->get(INTERFACE_IMPL, row, 0) == own; row++) {
            Class* const interface = classFromToken(image, decode(Coded::TypeDefOrRef, image->get(INTERFACE_IMPL, row, 1)), contextOf(cls));
            if (!interface) { fail(cls, "an interface is missing: %s", std::string(lost).c_str()); continue; }
            declared.push_back(interface);
            addInterface(interfaces, interface);
        }
    }
    for (Class* const interface : cls->emittedInterfaces) {
        declared.push_back(interface);
        addInterface(interfaces, interface);
    }
    if (cls->type.el == El::Var || cls->type.el == El::MVar) {
        readConstraints(cls);
        for (Class* const constraint : cls->constraints) if (constraint->isInterface()) addInterface(interfaces, constraint);
    }
    cls->declared = typeArena.copy(declared);
    cls->interfaces = typeArena.copy(interfaces);

    std::vector<Method*> slots;
    if (parent) slots.assign(parent->slots.begin(), parent->slots.end());
    if (cls->definition) {
        Class* const definition = cls->definition;
        needTable(definition);
        if (definition->failure) fail(cls, "%s", definition->failure);
        slots.resize(definition->slots.count);
        for (Method* const method : cls->methods) {
            method->slot = method->definition->slot;
            if (method->slot >= 0 && !cls->isInterface()) slots[size_t(method->slot)] = method;
        }
        if (definition->overrides) {
            cls->overrides = new std::vector<std::pair<Method*, Method*>>();
            for (const auto& [declaration, body] : *definition->overrides) {
                Method* declared = declaration;
                if (declaration->cls->open) {
                    Class* const where = inflate(&declaration->cls->type, contextOf(cls))->cls;
                    declared = methodIn(where, declaration->definition ? declaration->definition : declaration);
                }
                Method* const own = body->cls == definition ? methodIn(cls, body) : body;
                cls->overrides->push_back({declared, own});
                if (!declared->cls->isInterface() && declared->slot >= 0) slots[size_t(declared->slot)] = own;
            }
        }
    } else if (cls->isInterface()) {
        i32 slot = 0;
        for (Method* const method : cls->methods) if (method->isVirtual()) method->slot = slot++;
    } else {
        for (Method* const method : cls->methods) {
            if (!method->isVirtual()) continue;
            if (!(method->flags & flag::NEW_SLOT)) {
                for (size_t n = slots.size(); n-- > 0;) {
                    Method* const before = slots[n];
                    if (!before || before->cls == cls || !same(before->name, method->name) || !visible(method, before)) continue;
                    if (!sameSignature(before->signature(), method->signature())) continue;
                    method->slot = i32(n);
                    break;
                }
            }
            if (method->slot < 0) {
                method->slot = i32(slots.size());
                slots.push_back(nullptr);
            }
            slots[size_t(method->slot)] = method;
        }
    }
    if (!cls->definition && cls->token >> 24 == TYPE_DEF && image->rows[METHOD_IMPL]) {
        for (u32 row = image->find(METHOD_IMPL, 0, own); row && row <= image->rows[METHOD_IMPL] && image->get(METHOD_IMPL, row, 0) == own; row++) {
            Method* const body = methodFromToken(image, decode(Coded::MethodDefOrRef, image->get(METHOD_IMPL, row, 1)), contextOf(cls));
            Method* const declaration = methodFromToken(image, decode(Coded::MethodDefOrRef, image->get(METHOD_IMPL, row, 2)), contextOf(cls));
            if (!body || !declaration) { fail(cls, "a method it stands in for is missing: %s", std::string(lost).c_str()); continue; }
            if (!cls->overrides) cls->overrides = new std::vector<std::pair<Method*, Method*>>();
            cls->overrides->push_back({declaration, body});
            if (!declaration->cls->isInterface()) {
                needTable(declaration->cls);
                if (declaration->slot >= 0 && size_t(declaration->slot) < slots.size()) slots[size_t(declaration->slot)] = body;
            }
        }
    }
    if (cls->emitted && cls->overrides) {
        for (const auto& [declaration, body] : *cls->overrides) {
            if (declaration->cls->isInterface()) continue;
            needTable(declaration->cls);
            if (declaration->slot >= 0 && size_t(declaration->slot) < slots.size()) slots[size_t(declaration->slot)] = body;
        }
    }
    // A method that gives more than the one it stands in for has a slot of its own (.NET 5). Whoever
    // overrides it further down is meant through the old slot as well, the nearest parent first.
    for (Class* at = parent; at; at = at->parent) {
        if (!at->overrides) continue;
        for (const auto& [declaration, body] : *at->overrides) {
            if (declaration->cls->isInterface() || declaration->slot < 0 || body->slot < 0) continue;
            if (size_t(declaration->slot) >= slots.size() || size_t(body->slot) >= slots.size() || !body->token) continue;
            if (hasAttribute(body->cls->image, body->token, "System.Runtime.CompilerServices", "PreserveBaseOverridesAttribute")) slots[size_t(declaration->slot)] = slots[size_t(body->slot)];
        }
    }
    cls->slots = typeArena.copy(slots);
    if (parent) cls->finalizer = parent->finalizer;
    if (!cls->isInterface() && known.object && cls != known.object) {
        for (Method* const method : cls->slots) if (method && same(method->name, "Finalize") && !method->signature()->params.count && method->cls != known.object) cls->finalizer = method;
    }
    cls->hasFinalizer = cls->finalizer != nullptr;
    cls->inTable = false;
    cls->hasTable = true;
    return !cls->failure;
}

static u32 mapRow(Image* image, Table map, u32 owner) {
    for (u32 row = 1; row <= image->rows[map]; row++) if (image->get(map, row, 0) == owner) return row;
    return 0;
}

template <class F> static void eachAccessor(Class* cls, u32 token, F each) {
    Image* const image = cls->image;
    const u32 owner = encode(Coded::HasSemantics, token);
    for (u32 row = image->find(METHOD_SEMANTICS, column::SEMANTICS_OWNER, owner); row && row <= image->rows[METHOD_SEMANTICS]; row++) {
        if (image->get(METHOD_SEMANTICS, row, column::SEMANTICS_OWNER) != owner) break;
        const u32 method = image->get(METHOD_SEMANTICS, row, column::SEMANTICS_METHOD);
        for (Method* const candidate : cls->methods) if ((candidate->token & 0xFFFFFF) == method) each(image->get(METHOD_SEMANTICS, row, column::SEMANTICS_FLAGS), candidate);
    }
}

void needProperties(Class* cls) {
    const Guard guard(typeLock);
    if (cls->hasProperties) return;
    cls->hasProperties = true;
    needMethods(cls);
    if (cls->isArray() || cls->token >> 24 != TYPE_DEF) return;
    const u32 map = mapRow(cls->image, PROPERTY_MAP, cls->token & 0xFFFFFF);
    if (!map) return;
    u32 first, last;
    cls->image->range(PROPERTY_MAP, map, 1, PROPERTY, first, last);
    std::vector<Property> all;
    for (u32 row = first; row < last; row++) {
        Property property{cls, cls->image->text(PROPERTY, row, column::PROPERTY_NAME), nullptr, nullptr, PROPERTY << 24 | row, u16(cls->image->get(PROPERTY, row, column::PROPERTY_FLAGS)), nullptr};
        eachAccessor(cls, property.token, [&](u32 kind, Method* method) { if (kind & 2) property.get = method; if (kind & 1) property.set = method; });
        all.push_back(property);
    }
    cls->properties = typeArena.copy(all);
}

void needEvents(Class* cls) {
    const Guard guard(typeLock);
    if (cls->hasEvents) return;
    cls->hasEvents = true;
    needMethods(cls);
    if (cls->isArray() || cls->token >> 24 != TYPE_DEF) return;
    const u32 map = mapRow(cls->image, EVENT_MAP, cls->token & 0xFFFFFF);
    if (!map) return;
    u32 first, last;
    cls->image->range(EVENT_MAP, map, 1, EVENT, first, last);
    std::vector<Event> all;
    for (u32 row = first; row < last; row++) {
        Event event{cls, cls->image->text(EVENT, row, column::EVENT_NAME), nullptr, nullptr, nullptr, EVENT << 24 | row, u16(cls->image->get(EVENT, row, column::EVENT_FLAGS)), nullptr};
        eachAccessor(cls, event.token, [&](u32 kind, Method* method) {
            if (kind & 8) event.add = method;
            if (kind & 16) event.remove = method;
            if (kind & 32) event.raise = method;
        });
        all.push_back(event);
    }
    cls->events = typeArena.copy(all);
}

u8* staticsOf(Class* cls) {
    if (cls->statics) return cls->statics;
    const Guard guard(typeLock);
    if (cls->statics) return cls->statics;
    if (!needLayout(cls)) return nullptr;
    u8* const statics = static_cast<u8*>(takeNear(std::max(cls->staticSize, 8u), 16));
    for (const Field& field : cls->fields) {
        // Some fields come with what is in them.
        if (!(field.flags & 0x100) || !field.isStatic() || field.isLiteral() || field.perThread) continue;
        const u32 row = cls->image->find(FIELD_RVA, 1, field.token & 0xFFFFFF);
        const u32 size = sizeOf(field.type);
        if (const u8* const data = row ? cls->image->at(cls->image->get(FIELD_RVA, row, 0), size) : nullptr) memcpy(statics + field.offset, data, size);
    }
    cls->statics = statics;
    if (cls->staticPointers.any() && rootStatics) rootStatics(statics, cls);
    return statics;
}

// ---- Members

static u32 ownerOf(Image* image, int column, u32 row) {
    u32 low = 1, high = image->rows[TYPE_DEF] + 1;
    while (low + 1 < high) {
        const u32 middle = (low + high) / 2;
        if (image->get(TYPE_DEF, middle, column) <= row) low = middle; else high = middle;
    }
    return low;
}

Method* methodIn(Class* cls, Method* definition) {
    if (cls == definition->cls) return definition;
    needMethods(cls);
    Class* const open = definition->cls;
    for (Class* at = cls; at; at = at->parent) {
        if (at->definition != open) continue;
        needMethods(at);
        for (Method* const method : at->methods) if (method->definition == definition) return method;
    }
    return definition;
}

Method* genericDefinitionOf(Method* method) { return method->arguments && method->extra && method->special == Special::None ? static_cast<Method*>(method->extra) : method; }

Method* instantiate(Method* definition, const std::vector<Type*>& arguments) {
    const Guard guard(typeLock);
    if (definition->arguments.count != arguments.size()) return lose<Method>("%s takes %u types", definition->name, definition->arguments.count);
    if (sameArguments(definition->arguments, arguments)) return definition;
    const u64 hash = hashOf(definition, arguments);
    const auto range = methodInstances.equal_range(hash);
    for (auto it = range.first; it != range.second; ++it)
        if (it->second->extra == definition && sameArguments(it->second->arguments, arguments)) return it->second;
    Method* const method = near<Method>();
    method->cls = definition->cls;
    method->name = definition->name;
    method->token = definition->token;
    method->rva = definition->rva;
    method->flags = definition->flags;
    method->impl = definition->impl;
    method->slot = definition->slot;
    method->noInline = definition->noInline;
    method->definition = definition->definition ? definition->definition : definition;
    method->extra = definition;  // the method of the same class before its types were chosen
    method->arguments = typeArena.copy(arguments);
    methodInstances.emplace(hash, method);
    return method;
}

static Method* findBySignature(Class* cls, const char* name, Sig* sig, bool own) {
    needMethods(cls);
    for (Method* const method : cls->methods) {
        if (!same(method->name, name)) continue;
        Sig* const other = (own && method->definition ? method->definition : method)->signature();
        if (sameSignature(other, sig)) return method;
    }
    return nullptr;
}

Method* methodFromToken(Image* image, u32 token, const Context& context) {
    const u32 row = token & 0xFFFFFF;
    switch (token >> 24) {
        case METHOD_DEF: {
            if (!row || row >= image->methods.size()) break;
            const Guard guard(typeLock);
            if (!image->methods[row]) {
                Class* const cls = classFromDefinition(image, ownerOf(image, column::TYPE_METHODS, row));
                if (!cls) return nullptr;
                needMethods(cls);
            }
            return image->methods[row];
        }
        case MEMBER_REF: {
            if (!row || row > image->rows[MEMBER_REF]) break;
            const Guard guard(typeLock);
            const u32 parent = decode(Coded::MemberRefParent, image->get(MEMBER_REF, row, column::MEMBER_CLASS));
            const char* const name = image->text(MEMBER_REF, row, column::MEMBER_NAME);
            const Blob blob = image->blob(MEMBER_REF, row, column::MEMBER_SIGNATURE);
            Arena once;                  // there is one for every call in the code
            if (parent >> 24 == METHOD_DEF) return methodFromToken(image, parent, context);
            Class* const cls = parent >> 24 == MODULE_REF ? classFromDefinition(image, 1) : classFromToken(image, parent, context);
            if (!cls) return nullptr;
            if (cls->isArray()) {
                Reader reader{blob.data, blob.data + blob.size};
                Sig* const sig = readSignature(image, reader, contextOf(cls), once);
                needMethods(cls);
                for (Method* const method : cls->methods)
                    if (sig && same(method->name, name) && method->signature()->params.count == sig->params.count) return method;
                if (Method* const inherited = findBySignature(known.array, name, sig, false)) return inherited;
                return lose<Method>("%s::%s is not there", nameOf(cls).c_str(), name);
            }
            // Written in terms of the open type, so that is where it is looked for first.
            Class* const definition = cls->definition ? cls->definition : cls;
            Reader reader{blob.data, blob.data + blob.size};
            Sig* const sig = readSignature(image, reader, contextOf(definition), once);
            if (!sig) return nullptr;
            // A call with arguments of any number names them all; the method has the fixed ones.
            if (sig->varargs) sig->params = {sig->params.begin(), sig->fixed};
            if (Method* const found = findBySignature(cls, name, sig, true)) return found;
            Sig* const closed = inflate(sig, contextOf(cls), once);
            for (Class* at = cls->parent; at; at = at->parent) if (Method* const found = findBySignature(at, name, closed, false)) return found;
            return lose<Method>("the method %s::%s that %s needs is not there", nameOf(cls).c_str(), name, image->name.c_str());
        }
        case METHOD_SPEC: {
            if (!row || row > image->rows[METHOD_SPEC]) break;
            const Guard guard(typeLock);
            Method* const method = methodFromToken(image, decode(Coded::MethodDefOrRef, image->get(METHOD_SPEC, row, 0)), context);
            if (!method) return nullptr;
            const Blob blob = image->blob(METHOD_SPEC, row, 1);
            Reader reader{blob.data + 1, blob.data + blob.size};
            std::vector<Type*> arguments;
            for (u32 n = reader.number(); n; n--) {
                arguments.push_back(readType(image, reader, context));
                if (!arguments.back()) return nullptr;
            }
            return instantiate(method, arguments);
        }
        default: break;
    }
    return lose<Method>("a method that is not in %s", image->name.c_str());
}

Field* fieldFromToken(Image* image, u32 token, const Context& context) {
    const u32 row = token & 0xFFFFFF;
    const Guard guard(typeLock);
    if (token >> 24 == FIELD && row && row < image->fields.size()) {
        if (!image->fields[row]) {
            Class* const cls = classFromDefinition(image, ownerOf(image, column::TYPE_FIELDS, row));
            if (!cls) return nullptr;
            needFields(cls);
        }
        return image->fields[row];
    }
    if (token >> 24 != MEMBER_REF || !row || row > image->rows[MEMBER_REF]) return lose<Field>("a field that is not in %s", image->name.c_str());
    const u32 parent = decode(Coded::MemberRefParent, image->get(MEMBER_REF, row, column::MEMBER_CLASS));
    const char* const name = image->text(MEMBER_REF, row, column::MEMBER_NAME);
    Class* const cls = classFromToken(image, parent, context);
    if (!cls) return nullptr;
    if (Field* const field = findField(cls, name)) return field;
    return lose<Field>("the field %s::%s that %s needs is not there", nameOf(cls).c_str(), name, image->name.c_str());
}

Field* findField(Class* cls, const char* name, bool parents) {
    for (Class* at = cls; at; at = parents ? at->parent : nullptr) {
        needFields(at);
        for (Field& field : at->fields) if (same(field.name, name)) return &field;
    }
    return nullptr;
}

Method* findMethod(Class* cls, const char* name, int parameters, bool parents) {
    for (Class* at = cls; at; at = parents ? at->parent : nullptr) {
        needMethods(at);
        for (Method* const method : at->methods)
            if (same(method->name, name) && (parameters < 0 || method->signature()->params.count == u32(parameters))) return method;
    }
    return nullptr;
}

bool sameType(const Type* a, const Type* b) {
    if (a == b) return true;
    if (a->byref != b->byref || a->el != b->el) return false;
    const Class *x = a->cls, *y = b->cls;
    if (x == y) return true;
    switch (a->el) {
        case El::Var: case El::MVar: return x->number == y->number;
        case El::Ptr: case El::SzArray: return sameType(&x->element->type, &y->element->type);
        case El::Array: return x->rank == y->rank && sameType(&x->element->type, &y->element->type);
        default: break;
    }
    if (!x->open || !y->open || x->arguments.count != y->arguments.count) return false;
    if ((x->definition ? x->definition : x) != (y->definition ? y->definition : y)) return false;
    for (u32 n = 0; n < x->arguments.count; n++) if (!sameType(x->arguments[n], y->arguments[n])) return false;
    return x->arguments.count != 0;
}

bool sameSignature(const Sig* a, const Sig* b) {
    if (a == b) return true;
    if (!a || !b || a->params.count != b->params.count || a->hasThis != b->hasThis || a->generic != b->generic || !sameType(a->ret, b->ret)) return false;
    for (u32 n = 0; n < a->params.count; n++) if (!sameType(a->params[n], b->params[n])) return false;
    return true;
}

static Method* withArguments(Method* found, Method* asked) {
    if (!found || !asked->arguments || asked->isGenericDefinition() || !found->arguments) return found;
    if (sameArguments(found->arguments, {asked->arguments.begin(), asked->arguments.end()})) return found;
    return instantiate(found, {asked->arguments.begin(), asked->arguments.end()});
}

static Method* beforeArguments(Method* method) { return method->extra && method->arguments ? static_cast<Method*>(method->extra) : method; }

// What an interface does itself, where no class does it for it: of those that give a body for the
// method the one that comes after all others. None where two do so side by side, or where the last
// one takes the body away again.
static Method* byDefault(Class* cls, Method* method) {
    Class* const interface = method->cls;
    Method* best = method->isAbstract() ? nullptr : method;
    Class* from = interface;
    std::vector<Class*> beside;
    const auto after = [](Class* later, Class* earlier) { return std::find(later->interfaces.begin(), later->interfaces.end(), earlier) != later->interfaces.end(); };
    for (Class* const other : cls->interfaces) {
        needTable(other);
        if (!other->overrides || !after(other, interface)) continue;
        for (const auto& [declaration, body] : *other->overrides) {
            if (declaration != method) continue;
            if (after(other, from)) { best = body; from = other; }
            else if (!after(from, other)) beside.push_back(other);
        }
    }
    for (Class* const one : beside) if (!after(from, one)) return nullptr;
    return best && !best->isAbstract() ? best : nullptr;
}

static Method* interfaceTarget(Class* cls, Method* asked) {
    Method* const method = beforeArguments(asked);
    Class* interface = method->cls;
    needTable(cls);
    if (cls->type.el == El::SzArray && isArrayInterface(interface) && known.core) {
        // SZArrayHelper's methods are called with the array in the place of the helper.
        Class* const helper = findKnown("System", "SZArrayHelper");
        Method* const found = helper ? findMethod(helper, method->name, -1, false) : nullptr;
        if (!found) return nullptr;
        return found->arguments ? instantiate(found, {interface->arguments[0]}) : found;
    }
    if (cls->type.el == El::SzArray && isArrayInterface(interface)) {
        const char* const kind = interface->definition->name;
        const bool list = same(kind, "IList`1");
        std::string name = "InternalArray__";
        if (!list) name += std::string(kind, strcspn(kind, "`")) + "_";
        Method* const found = findMethod(known.array, (name + method->name).c_str(), -1, false);
        if (!found) return nullptr;
        return found->arguments ? instantiate(found, {interface->arguments[0]}) : found;
    }
    if (std::find(cls->interfaces.begin(), cls->interfaces.end(), interface) == cls->interfaces.end()) {
        // One that takes less or gives more will do.
        Class* suitable = nullptr;
        for (Class* const other : cls->interfaces) if (variantMatch(other, interface)) { suitable = other; break; }
        if (!suitable) return nullptr;
        needMethods(interface);
        needMethods(suitable);
        for (u32 n = 0; n < interface->methods.count; n++) {
            if (interface->methods[n] != method) continue;
            Method* const target = interfaceTarget(cls, suitable->methods[n]);
            return target ? withArguments(target, asked) : nullptr;
        }
        return nullptr;
    }
    Sig* const sig = method->signature();
    bool declares = false;
    for (Class* at = cls; at; at = at->parent) {
        needTable(at);
        if (!declares) {
            for (Class* const own : at->declared) {
                needTable(own);
                declares |= own == interface || std::find(own->interfaces.begin(), own->interfaces.end(), interface) != own->interfaces.end();
            }
            if (!declares) continue;
        }
        Method* found = nullptr;
        if (at->overrides) for (const auto& [declaration, body] : *at->overrides) if (declaration == method) found = body;
        if (!found) {
            for (Method* const own : at->methods) {
                if (!own->isVirtual() || (own->flags & flag::ACCESS_MASK) != flag::PUBLIC || !same(own->name, method->name)) continue;
                if (sameSignature(own->signature(), sig)) { found = own; break; }
            }
        }
        if (!found) continue;
        if (found->slot >= 0) found = cls->slots[size_t(found->slot)];
        return withArguments(found, asked);
    }
    Method* const body = byDefault(cls, method);
    return body ? withArguments(body, asked) : nullptr;
}

// The body of a static method of an interface for a type that implements it (C# 11): one the type
// or a parent of it names for it, else a public one alike, else what the interfaces do by default.
Method* staticTarget(Class* cls, Method* asked) {
    const Guard guard(typeLock);
    Method* const method = beforeArguments(asked);
    Class* const interface = method->cls;
    needTable(cls);
    // One that takes less or gives more will do.
    if (cls != interface && std::find(cls->interfaces.begin(), cls->interfaces.end(), interface) == cls->interfaces.end()) {
        Class* suitable = nullptr;
        for (Class* const other : cls->interfaces) if (variantMatch(other, interface)) { suitable = other; break; }
        if (!suitable) return nullptr;
        needMethods(interface);
        needMethods(suitable);
        for (u32 n = 0; n < interface->methods.count; n++) {
            if (interface->methods[n] != method) continue;
            Method* const target = staticTarget(cls, suitable->methods[n]);
            return target ? withArguments(target, asked) : nullptr;
        }
        return nullptr;
    }
    Sig* const sig = method->signature();
    for (Class* at = cls; at; at = at->parent) {
        needTable(at);
        if (at->overrides) for (const auto& [declaration, body] : *at->overrides) if (declaration == method) return withArguments(body, asked);
        if (at->isInterface()) continue;
        needMethods(at);
        for (Method* const own : at->methods) {
            if (!own->isStatic() || (own->flags & flag::ACCESS_MASK) != flag::PUBLIC || !same(own->name, method->name)) continue;
            if (sameSignature(own->signature(), sig)) return withArguments(own, asked);
        }
    }
    Method* const body = byDefault(cls, method);
    return body ? withArguments(body, asked) : nullptr;
}

Method* findTarget(Class* cls, Method* method) {
    if (!method->isVirtual() || !method->cls->isInterface()) return virtualTarget(cls, method);
    const Guard guard(typeLock);
    Method* const target = interfaceTarget(cls, method);
    return !target && cls->standIn ? standInMethod(cls, method) : target;
}

Method* virtualTarget(Class* cls, Method* method) {
    if (!method->isVirtual()) return method;
    if (method->cls->isInterface()) {
        const Guard guard(typeLock);
        auto& known = targets[mix(cls, uintptr_t(method))];
        for (const auto& [key, target] : known) if (key.first == cls && key.second == method) return target;
        Method* target = interfaceTarget(cls, method);
        if (!target && cls->standIn) target = standInMethod(cls, method);
        targets[mix(cls, uintptr_t(method))].push_back({{cls, method}, target});
        return target;
    }
    needTable(cls);
    needTable(method->cls);
    Method* const open = beforeArguments(method);
    if (open->slot < 0 || u32(open->slot) >= cls->slots.count) return method;
    return withArguments(cls->slots[u32(open->slot)], method);
}

// ---- Questions

bool isReference(const Type* type) { return !type->byref && type->cls->isReference() && type->el != El::Void; }
bool containsOpen(const Type* type) { return type->cls->open; }
Class* enumBase(Class* cls) { needFields(cls); return cls->element; }

u32 sizeOf(Type* type, u32* align) {
    u32 size = sizeof(void*), need = sizeof(void*);
    if (!type->byref && !isReference(type) && type->cls->valueType) {
        needLayout(type->cls);
        size = type->cls->size > HEADER ? type->cls->size - HEADER : 1;
        need = type->cls->align;
    }
    if (align) *align = need;
    return size;
}

bool subclassOf(Class* cls, Class* parent) {
    for (; cls; cls = cls->parent) if (cls == parent) return true;
    return false;
}

bool implements(Class* cls, Class* interface) {
    needTable(cls);
    if (cls->type.el == El::SzArray && isArrayInterface(interface)) return elementAssignable(cls->element, interface->arguments[0]->cls);
    for (Class* const own : cls->interfaces) if (own == interface) return true;
    if (interface->definition) for (Class* const own : cls->interfaces) if (variantMatch(own, interface)) return true;
    return false;
}

bool assignable(Class* from, Class* to) {
    if (from == to) return true;
    if (to == known.object) return from->type.el != El::Ptr && from->type.el != El::FnPtr;
    if (to->nullable) return to->arguments[0]->cls == from;
    if (to->isInterface()) return from->isInterface() && variantMatch(from, to) ? true : implements(from, to);
    if (to->isArray()) return from->type.el == to->type.el && from->rank == to->rank && elementAssignable(from->element, to->element);
    if (from->type.el == El::Var || from->type.el == El::MVar) needFields(from);
    if (to->delegate && variantMatch(from, to)) return true;
    return subclassOf(from, to);
}

void attributesOf(Image* image, u32 token, u32& first, u32& last) {
    const u32 owner = encode(Coded::HasCustomAttribute, token);
    first = last = image->find(CUSTOM_ATTRIBUTE, column::ATTRIBUTE_PARENT, owner);
    if (!first) return;
    while (last <= image->rows[CUSTOM_ATTRIBUTE] && image->get(CUSTOM_ATTRIBUTE, last, column::ATTRIBUTE_PARENT) == owner) last++;
}

bool hasAttribute(Image* image, u32 token, const char* space, const char* name) {
    u32 first, last;
    attributesOf(image, token, first, last);
    for (u32 row = first; row < last; row++) {
        const u32 ctor = decode(Coded::CustomAttributeType, image->get(CUSTOM_ATTRIBUTE, row, column::ATTRIBUTE_TYPE));
        if (ctor >> 24 == MEMBER_REF) {
            const u32 parent = decode(Coded::MemberRefParent, image->get(MEMBER_REF, ctor & 0xFFFFFF, column::MEMBER_CLASS));
            if (parent >> 24 == TYPE_REF && same(image->text(TYPE_REF, parent & 0xFFFFFF, column::TYPE_REF_NAME), name) &&
                same(image->text(TYPE_REF, parent & 0xFFFFFF, column::TYPE_REF_SPACE), space)) return true;
        } else if (ctor >> 24 == METHOD_DEF) {
            const u32 owner = ownerOf(image, column::TYPE_METHODS, ctor & 0xFFFFFF);
            if (same(image->text(TYPE_DEF, owner, column::TYPE_NAME), name) && same(image->text(TYPE_DEF, owner, column::TYPE_SPACE), space)) return true;
        }
    }
    return false;
}

std::string nameOf(const Class* cls, bool space) {
    if (cls->isArray()) return nameOf(cls->element, space) + (cls->type.el == El::SzArray ? "[]" : "[" + (cls->rank == 1 ? "*" : std::string(cls->rank - 1, ',')) + "]");
    if (cls->type.el == El::Ptr) return nameOf(cls->element, space) + "*";
    std::string out = cls->outer && cls->type.el != El::Var && cls->type.el != El::MVar ? nameOf(cls->outer->definition ? cls->outer->definition : cls->outer, space) + "/" : space && *cls->space ? std::string(cls->space) + "." : "";
    out += cls->name;
    if (cls->definition) {
        out += "<";
        for (u32 n = 0; n < cls->arguments.count; n++) out += (n ? ", " : "") + nameOf(cls->arguments[n]);
        out += ">";
    }
    return out;
}

std::string nameOf(const Type* type) { return nameOf(type->cls) + (type->byref ? "&" : ""); }

std::string nameOf(const Method* method, bool parameters) {
    std::string out = nameOf(method->cls) + ":" + method->name;
    if (method->arguments && !method->isGenericDefinition()) {
        out += "<";
        for (u32 n = 0; n < method->arguments.count; n++) out += (n ? ", " : "") + nameOf(method->arguments[n]);
        out += ">";
    }
    if (parameters) {
        const Sig* const sig = const_cast<Method*>(method)->signature();
        out += " (";
        for (u32 n = 0; n < sig->params.count; n++) out += (n ? "," : "") + nameOf(sig->params[n]);
        out += ")";
    }
    return out;
}

void forEachClass(void (*each)(Class*, void*), void* data) {
    std::vector<Class*> all;
    {
        const Guard guard(typeLock);
        all = allClasses;
    }
    for (Class* const cls : all) each(cls, data);
}

bool initTypes(Assembly* corlib) {
    known = {};
    Image* const image = corlib->image;
    const struct { Class** to; const char* name; } wanted[] = {
        {&known.object, "Object"}, {&known.valueType, "ValueType"}, {&known.enumeration, "Enum"}, {&known.voidType, "Void"},
        {&known.boolean, "Boolean"}, {&known.character, "Char"}, {&known.i1, "SByte"}, {&known.u1, "Byte"}, {&known.i2, "Int16"},
        {&known.u2, "UInt16"}, {&known.i4, "Int32"}, {&known.u4, "UInt32"}, {&known.i8, "Int64"}, {&known.u8, "UInt64"}, {&known.r4, "Single"},
        {&known.r8, "Double"}, {&known.i, "IntPtr"}, {&known.u, "UIntPtr"}, {&known.string, "String"}, {&known.array, "Array"},
        {&known.delegate, "Delegate"}, {&known.multicast, "MulticastDelegate"}, {&known.exception, "Exception"}, {&known.type, "Type"},
        {&known.nullable, "Nullable`1"}, {&known.typedRef, "TypedReference"}, {&known.attribute, "Attribute"},
        {&known.runtimeTypeHandle, "RuntimeTypeHandle"}, {&known.runtimeFieldHandle, "RuntimeFieldHandle"}, {&known.runtimeMethodHandle, "RuntimeMethodHandle"},
    };
    // Nothing may look into signatures until all of them are there.
    for (const auto& [to, name] : wanted) if (!(*to = findClass(image, "System", name))) return lose<Class>("System.%s is not in the class library", name);
    known.corlib = corlib;
    known.core = corlib->name.name == "System.Private.CoreLib";
    // Old players' library names the type of its types otherwise, and a thread is one object there.
    known.mono2 = !known.core && !findClass(image, "System.Threading", "InternalThread");
    if (!(known.runtimeType = findClass(image, "System", known.mono2 ? "MonoType" : "RuntimeType"))) return lose<Class>("System.%s is not in the class library", known.mono2 ? "MonoType" : "RuntimeType");
    known.thread = findKnown("System.Threading", "Thread");
    known.internalThread = known.mono2 || known.core ? known.thread : findKnown("System.Threading", "InternalThread");
    known.threadAbort = findKnown("System.Threading", "ThreadAbortException");
    return known.thread && known.internalThread && known.threadAbort;
}

} // namespace clr
