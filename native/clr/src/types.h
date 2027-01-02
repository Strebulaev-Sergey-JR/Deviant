// Types, their fields and methods, as programs see them once they are loaded.
#pragma once
#include "image.h"

namespace clr {

struct Object;
struct String;
struct Array;
struct VTable;
struct Sig;

// Kinds of types in signatures (ECMA-335 II.23.1.16).
enum class El : u8 {
    End = 0, Void = 1, Bool = 2, Char = 3, I1 = 4, U1 = 5, I2 = 6, U2 = 7, I4 = 8, U4 = 9, I8 = 10, U8 = 11, R4 = 12, R8 = 13, String = 14, Ptr = 15,
    ByRef = 16, Struct = 17, Class = 18, Var = 19, Array = 20, Inst = 21, TypedRef = 22, I = 24, U = 25, FnPtr = 27, Object = 28, SzArray = 29,
    MVar = 30, ModReq = 31, ModOpt = 32, Sentinel = 65, Pinned = 69,
};

// Pointers and by-reference types have a class of their own as well, so two types are the same
// when they are the same address.
struct Type {
    Class* cls = nullptr;
    El el = El::Void;
    bool byref = false;
};

struct Context {
    Span<Type*> cls, method;
    bool none() const { return !cls && !method; }
};

struct Field {
    Class* parent = nullptr;
    const char* name = "";
    Type* type = nullptr;
    u32 offset = 0;       // from the start of the object, or of the statics
    u32 token = 0;
    u16 flags = 0;
    bool perThread = false;
    Object* object = nullptr;  // for reflection, together with the class it was asked for
    bool isStatic() const { return flags & 0x10; }
    bool isLiteral() const { return flags & 0x40; }
};

struct Sig {
    Type* ret = nullptr;
    Span<Type*> params;
    bool hasThis = false, explicitThis = false, varargs = false;
    u8 convention = 0;
    u32 generic = 0;
    u32 fixed = 0;      // of a call with arguments of any number: how many of them are not among those
};

namespace flag {
enum : u32 { ABSTRACT_TYPE = 0x80, SEALED_TYPE = 0x100, IMPORT = 0x1000, INTERFACE = 0x20, BEFORE_FIELD_INIT = 0x100000, LAYOUT_MASK = 0x18, SEQUENTIAL = 8, EXPLICIT = 0x10 };
enum : u16 { STATIC = 0x10, FINAL = 0x20, VIRTUAL = 0x40, HIDE_BY_SIG = 0x80, NEW_SLOT = 0x100, STRICT = 0x200, ABSTRACT = 0x400, SPECIAL_NAME = 0x800, PINVOKE = 0x2000, ACCESS_MASK = 7, PUBLIC = 6 };
enum : u16 { CODE_MASK = 3, CODE_RUNTIME = 3, SYNCHRONIZED = 0x20, NO_INLINING = 8, AGGRESSIVE_INLINING = 0x100, INTERNAL_CALL = 0x1000, NO_OPTIMIZATION = 0x40 };
}

enum class Special : u8 { None, DelegateCtor, DelegateInvoke, DelegateBegin, DelegateEnd, ArrayCtor, ArrayGet, ArraySet, ArrayAddress, Synthetic, Written };

struct Code;  // what a method was compiled to, see code.h

// Begins as Mono's does: a mod loader writes into the second number itself, so that no caller takes
// into itself a method that it is about to change.
struct Method {
    u16 flags = 0, impl = 0;
    u32 token = 0;
    Class* cls = nullptr;
    const char* name = "";
    Sig* sig = nullptr;             // read when it is first asked for, see signature()
    u32 rva = 0;
    i32 slot = -1;
    Special special = Special::None;
    bool noInline = false, tried = false;
    Method* definition = nullptr;   // of a method with chosen types, or the same method of the open class
    Span<Type*> arguments;          // the chosen types, or the parameters themselves in a definition
    std::atomic<void*> code{nullptr};
    void* stub = nullptr;           // can always be called
    void* unboxing = nullptr;       // the same for a boxed value
    void* internal = nullptr;       // the function behind an internal call
    void* native = nullptr;         // the address programs outside get
    const Code* compiled = nullptr;
    void* extra = nullptr;          // what a made-up method needs to know
    void* shape = nullptr;          // where its arguments go, see code.h
    i8 returns = -1;                // whether it ever does, once that was looked at
    Object* object = nullptr;       // for reflection

    Sig* signature() { return sig ? sig : readOwnSignature(); }
    Sig* readOwnSignature();
    bool isStatic() const { return flags & flag::STATIC; }
    bool isVirtual() const { return flags & flag::VIRTUAL; }
    bool isAbstract() const { return flags & flag::ABSTRACT; }
    bool isInternal() const { return impl & flag::INTERNAL_CALL; }
    bool isPInvoke() const { return flags & flag::PINVOKE; }
    bool isGenericDefinition() const { return arguments && !extra; }
    bool isCtor() const { return (flags & flag::SPECIAL_NAME) && same(name, ".ctor"); }
    bool isCctor() const { return (flags & flag::SPECIAL_NAME) && same(name, ".cctor"); }
};

static_assert(offsetof(Method, impl) == 2);

struct Property { Class* parent; const char* name; Method* get; Method* set; u32 token; u16 flags; Object* object; };
struct Event { Class* parent; const char* name; Method* add; Method* remove; Method* raise; u32 token; u16 flags; Object* object; };

// What is told about references inside a value: which of its words hold one.
struct Pointers {
    u64 bits = 0;                  // the first 64 words, each as wide as an address
    Span<u32> more;                // words beyond them
    bool any() const { return bits || more; }
};

enum class Init : u8 { No, Running, Done, Failed };

struct Class {
    Image* image = nullptr;
    const char* name = "";
    const char* space = "";
    Class* parent = nullptr;
    Class* outer = nullptr;
    u32 token = 0;                 // of the definition, 0 for made types
    u32 flags = 0;
    Type type, byref;

    Class* element = nullptr;      // of an array or a pointer; the number type of an enum
    u8 rank = 0;                   // of an array that is not a plain one
    bool valueType = false, enumType = false, delegate = false, nullable = false, open = false;
    bool hasFinalizer = false, blittable = false;
    bool emitted = false;          // made from a TypeBuilder, no rows of a file tell of it
    Span<Class*> emittedInterfaces;
    bool untold = false;            // a value with bytes that no field tells of, as a fixed buffer has
    bool standIn = false;           // of objects of COM and proxies, which stand for something else

    Class* definition = nullptr;   // List`1 for a List<int>
    Span<Type*> arguments;         // int for a List<int>; T for List`1

    // A parameter of a generic type or method.
    u32 number = 0;
    u16 constraintFlags = 0;
    Method* ofMethod = nullptr;
    Span<Class*> constraints;

    // Made step by step, each only when it is needed.
    std::atomic<bool> hasLayout{false}, hasFields{false}, hasMethods{false}, hasTable{false}, hasProperties{false}, hasEvents{false};
    bool inLayout = false, inTable = false;
    const char* failure = nullptr;
    u32 size = 0;                  // of an object, with its header
    u32 align = 1;
    u32 staticSize = 0, elementSize = 0;
    Pointers pointers, staticPointers;
    bool hasPointers = false;

    Span<Field> fields;
    Span<Method*> methods;
    Span<Property> properties;
    Span<Event> events;
    Span<Class*> declared;         // interfaces of its own
    Span<Class*> interfaces;       // all of them
    Span<Class*> supers;           // from object down to itself
    Span<Method*> slots;
    std::vector<std::pair<Method*, Method*>>* overrides = nullptr;  // declaration, body

    Method* cctor = nullptr;
    Method* finalizer = nullptr;
    std::atomic<Init> init{Init::No};
    void* initThread = nullptr;
    Object* initFailure = nullptr;
    std::atomic<VTable*> table{nullptr};
    u8* statics = nullptr;

    Object* typeObject = nullptr;
    Object* byrefObject = nullptr;
    void* userData = nullptr;
    std::atomic<Class*> arrayOf{nullptr}, pointerTo{nullptr};
    Class* castSource = nullptr;   // the last class that was one of this interface
    void* marshalInfo = nullptr;
    void* extra = nullptr;

    bool isInterface() const { return flags & flag::INTERFACE; }
    bool isArray() const { return type.el == El::SzArray || type.el == El::Array; }
    bool isReference() const { return !valueType && type.el != El::Ptr && type.el != El::FnPtr && type.el != El::Void; }
    bool isGenericDefinition() const { return arguments && !definition; }
    u32 valueSize() const { return size - HEADER; }
    // How a value of it is kept: the numbers of an enum are numbers.
    El storage() const { return enumType && element ? element->type.el : type.el; }
};

struct Assembly {
    Image* image = nullptr;
    AssemblyName name;
    std::string folder;
    std::vector<Assembly*> references;
    Object* object = nullptr;
    Object* module = nullptr;
    bool byPlayer = false;         // its internal calls come from the program around us
};

// The classes the engine itself needs, and where their fields are.
struct Known {
    Assembly* corlib = nullptr;
    Class *object, *valueType, *enumeration, *string, *array, *delegate, *multicast, *exception, *type, *nullable, *typedRef;
    Class *voidType, *boolean, *character, *i1, *u1, *i2, *u2, *i4, *u4, *i8, *u8, *r4, *r8, *i, *u;
    Class *runtimeType, *thread, *internalThread, *threadAbort, *attribute, *runtimeTypeHandle, *runtimeFieldHandle, *runtimeMethodHandle;
    bool mono2;   // the class library of old players, .NET 2.0 and 3.5
    bool core;    // that of .NET 5 and later, System.Private.CoreLib, see core.h
};
extern Known known;

extern std::recursive_mutex typeLock;
extern Arena typeArena;                  // only with the lock
const char* kept(const std::string& text);
// A class that holds nothing yet, and how large a number of one of the plain kinds is. Only with the lock.
Class* newClass();
u32 primitiveSize(El el);
// Says of a method without code what the engine does in its place, as for delegates.
void markSpecial(Class* cls, Method* method);

void* takeNear(size_t size, size_t align = 8);
size_t nearUsed();

// Loading.
Image* openImage(const char* path, std::string* why);
Image* openImage(const u8* data, size_t size, bool copy, const char* path, std::string* why);
// Bytes of assemblies that were handed over in memory: those the engine holds a copy of, and those it reads
// from their files instead.
u64 assemblyBytesCopied();
u64 assemblyBytesFromFiles();
Assembly* loadAssembly(const char* path, std::string* why);
Assembly* loadAssembly(Image* image);
Assembly* findAssembly(const AssemblyName& name, Assembly* asking);
Assembly* loadedAssembly(std::string_view name);
Assembly* referencedAssembly(Image* image, u32 row);
extern std::vector<Assembly*> assemblies;
extern std::vector<std::string> searchFolders;
extern Assembly* (*askForAssembly)(const AssemblyName& name, Assembly* asking);
extern void (*tellOfAssembly)(Assembly* assembly);   // one was loaded
extern u32 threadStaticsUsed;           // how much of what each thread has for them is given out
extern void (*rootStatics)(u8* at, Class* cls);  // the collector's, which has to know of them

// Finding types.
Class* classFromToken(Image* image, u32 token, const Context& context = {});
Class* classFromDefinition(Image* image, u32 row);
Class* findClass(Image* image, const char* space, const char* name, bool ignoreCase = false);
Class* findNested(Class* outer, const char* name, bool ignoreCase = false);
Class* findKnown(const char* space, const char* name);
Class* arrayOf(Class* element);
Class* arrayOf(Class* element, u32 rank);
Class* pointerTo(Type* target);
Class* instantiate(Class* definition, const std::vector<Type*>& arguments);
Class* functionPointer(Sig* sig);
Type* readType(Image* image, Reader& reader, const Context& context);
Sig* readSignature(Image* image, Reader& reader, const Context& context, Arena& into = typeArena);
Type* inflate(Type* type, const Context& context);
inline Context contextOf(const Class* cls) { return {cls->arguments, {}}; }
inline Context contextOf(const Method* method) { return {method->cls->arguments, method->arguments}; }

// Filling them in. All of them give false when the type cannot be used, and say why in failure.
bool needFields(Class* cls);
bool needLayout(Class* cls);
bool needMethods(Class* cls);
bool needTable(Class* cls);
void needProperties(Class* cls);
void needEvents(Class* cls);
u8* staticsOf(Class* cls);
bool fail(Class* cls, const char* pattern, ...) __attribute__((format(printf, 2, 3)));

// Members.
Method* methodFromToken(Image* image, u32 token, const Context& context);
Field* fieldFromToken(Image* image, u32 token, const Context& context);
Method* instantiate(Method* definition, const std::vector<Type*>& arguments);
Method* genericDefinitionOf(Method* method);        // before its types were chosen, or itself
Method* methodIn(Class* cls, Method* definition);  // the method of a class with chosen types that belongs to one of the open class
Method* findMethod(Class* cls, const char* name, int parameters = -1, bool parents = true);
Field* findField(Class* cls, const char* name, bool parents = true);
Method* virtualTarget(Class* cls, Method* method);
Method* findTarget(Class* cls, Method* method);     // the same without keeping it, for who asks only once
Method* staticTarget(Class* cls, Method* method);   // of a static method of an interface, or null
bool sameType(const Type* a, const Type* b);
bool sameSignature(const Sig* a, const Sig* b);
const char* missing();  // what the last failed search was after

// Questions about types.
bool assignable(Class* from, Class* to);
bool implements(Class* cls, Class* interface);
bool subclassOf(Class* cls, Class* parent);
u32 sizeOf(Type* type, u32* align = nullptr);
bool isReference(const Type* type);
bool containsOpen(const Type* type);
bool hasAttribute(Image* image, u32 token, const char* space, const char* name);
// The rows of the attributes of a member: [first, last).
void attributesOf(Image* image, u32 token, u32& first, u32& last);
Class* enumBase(Class* cls);
std::string nameOf(const Class* cls, bool space = true);
std::string nameOf(const Type* type);
std::string nameOf(const Method* method, bool parameters = false);
void forEachClass(void (*each)(Class*, void*), void* data);

// The words of a value that hold references, offset by words from its start.
template <class F> void eachPointer(const Pointers& pointers, F each) {
    for (u64 bits = pointers.bits; bits; bits &= bits - 1) each(u32(__builtin_ctzll(bits)));
    for (const u32 word : pointers.more) each(word);
}

bool initTypes(Assembly* corlib);

} // namespace clr
