#include "standin.h"

#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "helpers.h"
#include "icalls.h"
#include "import.h"
#include "locks.h"
#include "marshal.h"
#include "reflection.h"

namespace clr {

namespace {

// Its functions are stdcall where that is another thing than cdecl, on 32-bit Windows.
#ifdef _WIN32
#define COM_CALL __stdcall
#else
#define COM_CALL
#endif

using Maker = std::function<void(Importer&, Importer::Level&)>;

Class* libraryClass(const char* space, const char* name) { return findClass(known.object->image, space, name); }
Class* comClass() { static Class* const cls = libraryClass("System", "__ComObject"); return cls; }
Class* proxyClass() { static Class* const cls = libraryClass("System.Runtime.Remoting.Proxies", "TransparentProxy"); return cls; }

Object* realProxyOf(Object* proxy) { return get<Object*>(proxy, CLR_FIELD(proxy->cls(), "_rp")); }
Class* proxiedBy(Object* real) {
    Class* const cls = KNOWN("System.Runtime.Remoting.Proxies", "RealProxy");
    Object* const type = get<Object*>(real, CLR_FIELD(cls, "class_to_proxy"));
    return type ? typeFrom(type)->cls : nullptr;
}

// ---- What is said about a class of COM

struct Guid { u8 bytes[16]; };
constexpr Guid UNKNOWN_ID = {{0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46}};

bool parseGuid(std::string_view text, Guid& out) {
    u8 raw[16] = {};
    int count = 0;
    for (const char c : text) {
        const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0) continue;
        if (count == 32) return false;
        raw[count / 2] = u8(raw[count / 2] << 4 | digit);
        count++;
    }
    if (count != 32) return false;
    // The first three parts are numbers, which lie the other way round.
    static const int order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    for (int n = 0; n < 16; n++) out.bytes[n] = raw[order[n]];
    return true;
}

// The bytes of an attribute of a type, behind the mark they begin with.
Blob attributeValue(Class* cls, const char* name) {
    u32 first, last;
    attributesOf(cls->image, cls->token, first, last);
    for (u32 row = first; row < last; row++) {
        const Class* const of = attributeClass(cls->image, row);
        if (!of || !same(of->name, name)) continue;
        const Blob value = cls->image->blob(CUSTOM_ATTRIBUTE, row, column::ATTRIBUTE_VALUE);
        if (value.size > 2) return {value.data + 2, value.size - 2};
    }
    return {nullptr, 0};
}

bool guidOf(Class* cls, Guid& out) {
    const Blob value = attributeValue(cls, "GuidAttribute");
    if (!value.size) return false;
    Reader reader{value.data, value.data + value.size};
    const u32 length = reader.number();
    if (length > u32(reader.end - reader.at)) return false;
    return parseGuid(std::string_view(reinterpret_cast<const char*>(reader.at), length), out);
}

// Where a method of an interface stands in its table: behind the three of IUnknown, and behind the
// four of IDispatch as well unless the interface says it goes without.
u32 slotOf(Method* method) {
    Class* const cls = method->cls;
    const Blob value = attributeValue(cls, "InterfaceTypeAttribute");
    u32 at = value.size && value.data[0] == 1 ? 3 : 7;
    needMethods(cls);
    for (const Method* const one : cls->methods) {
        if (one == method) break;
        if (!one->isStatic()) at++;
    }
    return at;
}

// ---- Objects of COM

template <class F> F entry(void* object, int at) { return reinterpret_cast<F>((*static_cast<void***>(object))[at]); }
i32 query(void* object, const Guid& wanted, void** found) { return entry<i32 (COM_CALL *)(void*, const void*, void**)>(object, 0)(object, &wanted, found); }
u32 releaseOne(void* object) { return entry<u32 (COM_CALL *)(void*)>(object, 2)(object); }

std::mutex comLock;
std::unordered_map<void*, u32> byUnknown;   // a weak handle of the object that stands for it
struct Interface { Class* cls; void* pointer; };
std::unordered_map<Object*, std::vector<Interface>> interfacesHeld;

void checkResultOfCom(i32 result) {
    if (result >= 0) return;
    static Method* const tell = findMethod(KNOWN("System.Runtime.InteropServices", "Marshal"), "ThrowExceptionForHR", 1);
    void* arguments[] = {&result};
    invoke(tell, nullptr, arguments, nullptr);
}

// The count of what is left behind, as ReleaseComObject gives it: there is one object for each, so none.
void releaseCom(Object* self) {
    void* unknown;
    std::vector<Interface> interfaces;
    {
        const std::lock_guard guard(comLock);
        void*& held = self->at<void*>(CLR_FIELD(comClass(), "iunknown")->offset);
        unknown = held;
        if (!unknown) return;
        held = nullptr;
        if (const auto found = interfacesHeld.find(self); found != interfacesHeld.end()) {
            interfaces = std::move(found->second);
            interfacesHeld.erase(found);
        }
        if (const auto found = byUnknown.find(unknown); found != byUnknown.end()) {
            Object* const other = handleTarget(found->second);
            if (!other || other == self) { freeHandle(found->second); byUnknown.erase(found); }
        }
    }
    for (const Interface& one : interfaces) releaseOne(one.pointer);
    releaseOne(unknown);
}

void* unknownOf(Object* object) {
    void* const unknown = object->at<void*>(CLR_FIELD(comClass(), "iunknown")->offset);
    if (!unknown) raise(makeException("System.Runtime.InteropServices", "InvalidComObjectException", "COM object that has been separated from its underlying RCW cannot be used."));
    return unknown;
}

// The pointer a call through an interface goes by.
void* comForCall(Object* self, Class* wanted) {
    void* const pointer = comInterfaceOf(self, wanted);
    if (!pointer) raise("InvalidCastException", kept("Unable to cast COM object to " + nameOf(wanted) + ": the interface is not supported."));
    return pointer;
}

Value argumentOf(Importer& to, const Importer::Level& own, size_t n) {
    const Importer::Argument& one = own.arguments[n];
    if (!one.value.isStruct()) return {one.value.ins, one.type};
    return to.loadValue(one.type, to.slotAddress(one.slot), 0, nullptr, 0);
}

// How the arguments of a method of COM travel: as those of any function of the system, except that
// without a word to the contrary a text is a BSTR and a truth value a VARIANT_BOOL.
const Outside* comOutsideOf(Method* method) {
    auto* const all = new Outside(*outsideOf(method));
    all->plainResult = method->impl & 0x80;     // PreserveSig
    all->keepsError = false;
    Method* const from = method->definition ? method->definition : method;
    Image* const image = from->cls->image;
    std::vector<bool> said(all->arguments.size() + 1);
    if (from->token >> 24 == METHOD_DEF) {
        u32 first, last;
        image->range(METHOD_DEF, from->token & 0xFFFFFF, column::METHOD_PARAMS, PARAM, first, last);
        for (u32 row = first; row < last; row++) {
            const u32 number = image->get(PARAM, row, column::PARAM_SEQUENCE);
            if (number < said.size()) said[number] = image->get(PARAM, row, column::PARAM_FLAGS) & 0x2000;
        }
    }
    const auto usual = [&](Passing& passing, bool told) {
        if (told) return;
        if (passing.type.way == Way::Text || passing.type.way == Way::Wide) passing.type.way = Way::Bstr;
        else if (passing.type.way == Way::Flag4) passing.type = {Way::Flag2, 2, 2};
        else if (passing.type.way == Way::Object && passing.type.cls == known.object) passing.type = {Way::Variant, VARIANT_SIZE, 8, known.object};
    };
    for (size_t n = 0; n < all->arguments.size(); n++) {
        usual(all->arguments[n], said[n + 1]);
        if (all->arguments[n].sizeParam >= 0) all->arguments[n].sizeParam++;    // the object goes first
    }
    const Sig* const sig = method->signature();
    if (sig->ret->el != El::Void || sig->ret->byref) usual(all->result, said[0]);
    if (all->result.sizeParam >= 0) all->result.sizeParam++;
    all->arguments.insert(all->arguments.begin(), Passing{});   // the object itself, a pointer as it is
    return all;
}

void callCom(Method* method, Importer& to, Importer::Level& own) {
    const Sig* const sig = method->signature();
    Ins* const pointer = to.helper(comForCall, K_PTR, {own.arguments[0].value.ins, to.symbol(SymKind::ClassPtr, method->cls)});
    Ins* const table = to.load(M_PTR, pointer, 0, nullptr, 0);
    Ins* const function = to.load(M_PTR, table, i64(slotOf(method)) * i64(sizeof(void*)), nullptr, 0);
    std::vector<Value> arguments{{pointer, &known.i->type}};
    for (size_t n = 1; n < own.arguments.size(); n++) arguments.push_back(argumentOf(to, own, n));
    Sig* whole;
    {
        const Guard guard(typeLock);
        std::vector<Type*> types{&known.i->type};
        types.insert(types.end(), sig->params.begin(), sig->params.end());
        whole = typeArena.make<Sig>();
        whole->ret = sig->ret;
        whole->params = typeArena.copy(types);
    }
    to.importNative(*comOutsideOf(method), whole, arguments, function);
}

// ---- Proxies

// What the method gave, put where compiled code expects it.
void give(void* to, Object* object, Type* type) {
    Class* const cls = type->cls;
    if (!cls->valueType) {
        if (object && !isInstance(object, cls)) raise("InvalidCastException", "Return type mismatch.");
        store(static_cast<Object**>(to), object);
        return;
    }
    if (cls->nullable) return help::unboxNullable(to, object, cls);
    if (!object) raise("NullReferenceException", "A proxy gave no value where one is needed.");
    if (object->cls() != cls && !(cls->enumType || object->cls()->enumType)) raise("InvalidCastException", "Return type mismatch.");
    copyValue(to, object->value(), cls);
}

// A call of a method of an interface on a proxy: one message to RealProxy.Invoke, and its answer.
void callProxy(Method* method, Object* self, void** arguments, void* result) {
    const Sig* const sig = method->signature();
    const u32 count = sig->params.count;
    Object* const real = realProxyOf(self);
    Class* const messageClass = KNOWN("System.Runtime.Remoting.Messaging", "MonoMethodMessage");
    Method* const make = constructorOf(messageClass, {KNOWN("System.Reflection", "MethodBase"), arrayOf(known.object)});
    if (!make) raise("NotSupportedException", "This class library has no messages for a proxy.");
    Object* const message = newObject(messageClass);
    void* with[] = {methodObject(method), nullptr};
    invoke(make, message, with, nullptr);
    Array* const values = get<Array*>(message, CLR_FIELD(messageClass, "args"));
    for (u32 n = 0; n < count && n < values->length; n++) store(&values->items<Object*>()[n], box(sig->params[n]->cls, arguments[n]));
    Class* const realClass = KNOWN("System.Runtime.Remoting.Proxies", "RealProxy");
    Class* const returned = KNOWN("System.Runtime.Remoting.Messaging", "IMethodReturnMessage");
    needTable(returned);
    Method* const handle = virtualTarget(real->cls(), findMethod(realClass, "Invoke", 1));
    void* given[] = {message};
    Object* const answer = invoke(handle, real, given, nullptr);
    if (!answer) raise("NullReferenceException", "RealProxy.Invoke gave no answer.");
    const auto ask = [&](const char* name) { return invoke(virtualTarget(answer->cls(), findMethod(returned, name, 0)), answer, nullptr, nullptr); };
    if (Object* const thrown = ask("get_Exception")) raise(thrown);
    bool writes = false;
    for (u32 n = 0; n < count; n++) writes |= sig->params[n]->byref;
    if (writes) {
        // Those it may write to come back in their order.
        const auto* const out = static_cast<Array*>(ask("get_OutArgs"));
        u64 at = 0;
        for (u32 n = 0; out && n < count && at < out->length; n++) {
            if (!sig->params[n]->byref) continue;
            give(arguments[n], const_cast<Array*>(out)->items<Object*>()[at++], sig->params[n]);
        }
    }
    if (sig->ret->el != El::Void) give(result, ask("get_ReturnValue"), sig->ret);
}

void callThroughProxy(Method* method, Importer& to, Importer::Level& own) {
    const Sig* const sig = method->signature();
    const u32 count = sig->params.count;
    for (const Type* const type : sig->params) if (type->el == El::Ptr || type->el == El::FnPtr) { to.unsupported("a proxy is handed an address"); return; }
    if (sig->ret->byref || sig->ret->el == El::Ptr || sig->ret->el == El::FnPtr) { to.unsupported("a proxy gives an address"); return; }
    Slot* const pointers = to.c.newSlot(u32((count ? count : 1) * sizeof(void*)), 8);
    pointers->exposed = true;
    for (u32 n = 0; n < count; n++) {
        Type* const type = sig->params[n];
        const Value value = argumentOf(to, own, n + 1);
        Ins* address = value.ins;
        if (!type->byref) {
            Slot* const slot = value.isStruct() ? value.slot : to.temporary(type);
            slot->exposed = true;
            if (!value.isStruct()) to.storeValue(type, to.slotAddress(slot), 0, value, nullptr, 0);
            address = to.slotAddress(slot);
        }
        to.store(M_PTR, to.slotAddress(pointers), i64(n) * i64(sizeof(void*)), address, nullptr, 0);
    }
    const bool gives = sig->ret->el != El::Void;
    Slot* const result = gives ? to.temporary(sig->ret) : nullptr;
    if (gives) { result->exposed = true; to.zero(to.slotAddress(result), sig->ret); }
    to.helper(callProxy, K::None, {to.symbol(SymKind::MethodPtr, method), own.arguments[0].value.ins, to.slotAddress(pointers), gives ? to.slotAddress(result) : to.number(K_PTR, 0)});
    if (gives) to.push(to.loadValue(sig->ret, to.slotAddress(result), 0, nullptr, 0));
}

std::unordered_map<Method*, Method*> comMethods, proxyMethods;   // under typeLock

// ---- What the class library asks

const Internal all[] = {
    INTERNAL("System.Runtime.InteropServices.Marshal::GetObjectForCCW", (void* pointer) -> Object* { return comObjectFor(pointer); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::ReleaseComObjectInternal", (Object* object) -> i32 { if (!isComObject(object)) return -1; releaseCom(object); return 0; }),
    INTERNAL("System.Runtime.InteropServices.Marshal::GetIUnknownForObjectInternal", (Object* object) -> void* {
        if (!object) raiseNull("o");
        if (!isComObject(object)) raise("NotSupportedException", "Only objects of COM have an IUnknown here.");
        return unknownOf(object);
    }),
    INTERNAL("System.__ComObject::ReleaseInterfaces", (Object* self) -> void { releaseCom(self); }),
    INTERNAL("System.__ComObject::GetInterfaceInternal", (Object* self, Object* type, bool raising) -> void* {
        void* const pointer = comInterfaceOf(self, typeFrom(type)->cls);
        if (!pointer && raising) raise("InvalidCastException", "The interface is not supported.");
        return pointer;
    }),
    INTERNAL("System.Runtime.Remoting.Proxies.RealProxy::InternalGetTransparentProxy", (Object* real, String*) -> Object* {
        Class* const cls = proxyClass();
        Class* const proxied = proxiedBy(real);
        if (!cls || !proxied || !proxied->isInterface() || !needTable(cls)) raise("NotSupportedException", "A proxy stands for an interface only.");
        cls->standIn = true;
        Object* const made = newObject(cls);
        store(&made->at<Object*>(CLR_FIELD(cls, "_rp")->offset), real);
        return made;
    }),
    INTERNAL("System.Runtime.Remoting.Proxies.RealProxy::InternalGetProxyType", (Object* proxy) -> Object* {
        Class* const proxied = proxiedBy(realProxyOf(proxy));
        return proxied ? typeObject(&proxied->type) : nullptr;
    }),
};

} // namespace

bool isComObject(Object* object) { return object && comClass() && object->cls() == comClass(); }
bool isProxy(Object* object) { return object && proxyClass() && object->cls() == proxyClass(); }
i32 isComObjectCall(Object* object) {
    if (!object) raiseNull("o");
    return isComObject(object);
}
// As Marshal.ReleaseComObject: how many are left, and there is one object for each.
i32 releaseComObject(Object* object) {
    if (!object) raiseNull("o");
    if (!isComObject(object)) raise("ArgumentException", "Value must be a Com object.");
    releaseCom(object);
    return 0;
}

bool standInIs(Object* object, Class* cls) {
    Class* const own = object->cls();
    if (assignable(own, cls)) return true;
    if (own == comClass()) return cls->isInterface() && (cls->flags & flag::IMPORT) && comInterfaceOf(object, cls);
    if (own != proxyClass()) return false;
    Class* const proxied = proxiedBy(realProxyOf(object));
    return proxied && assignable(proxied, cls);
}

Method* standInMethod(Class* cls, Method* method) {
    const bool com = cls == comClass() && (method->cls->flags & flag::IMPORT);
    if (!com && cls != proxyClass()) return nullptr;
    if (!method->signature() || method->isGenericDefinition()) return nullptr;
    const Guard guard(typeLock);
    Method*& made = (com ? comMethods : proxyMethods)[method];
    if (made) return made;
    auto* const one = new (takeNear(sizeof(Method), 16)) Method();
    one->cls = method->cls;
    one->name = method->name;
    one->sig = method->signature();
    one->special = Special::Synthetic;
    one->noInline = true;
    one->extra = new Maker([method, com](Importer& to, Importer::Level& own) {
        if (com) callCom(method, to, own);
        else callThroughProxy(method, to, own);
    });
    return made = one;
}

Object* comObjectFor(void* pointer) {
    if (!pointer) raiseNull("pUnk");
    Class* const cls = comClass();
    if (!cls || !needTable(cls)) raise("NotSupportedException", "This class library has no objects of COM.");
    // Whoever has two pointers to one object is to get one object for both.
    void* unknown = nullptr;
    checkResultOfCom(query(pointer, UNKNOWN_ID, &unknown));
    if (!unknown) raise("InvalidCastException", "The object has no IUnknown.");
    cls->standIn = true;
    Object* const made = newObject(cls);
    made->at<void*>(CLR_FIELD(cls, "iunknown")->offset) = unknown;
    // Its finalizer lets go of the pointers only when this says there is something to let go of.
    made->at<void*>(CLR_FIELD(cls, "hash_table")->offset) = reinterpret_cast<void*>(uptr(1));
    Object* before = nullptr;
    {
        const std::lock_guard guard(comLock);
        u32& handle = byUnknown[unknown];
        if (handle) before = handleTarget(handle);
        if (!before) {
            if (handle) setHandleTarget(handle, made);
            else handle = newHandle(made, Hold::Weak);
        }
    }
    if (!before) return made;
    made->at<void*>(CLR_FIELD(cls, "iunknown")->offset) = nullptr;
    releaseOne(unknown);
    return before;
}

void* comInterfaceOf(Object* object, Class* wanted) {
    void* const unknown = unknownOf(object);
    {
        const std::lock_guard guard(comLock);
        if (const auto found = interfacesHeld.find(object); found != interfacesHeld.end())
            for (const Interface& one : found->second) if (one.cls == wanted) return one.pointer;
    }
    Guid id;
    if (!guidOf(wanted, id)) return nullptr;
    void* pointer = nullptr;
    if (query(unknown, id, &pointer) < 0 || !pointer) return nullptr;
    const std::lock_guard guard(comLock);
    std::vector<Interface>& held = interfacesHeld[object];
    for (const Interface& one : held) if (one.cls == wanted) { releaseOne(pointer); return one.pointer; }
    held.push_back({wanted, pointer});
    return pointer;
}

void* comPointerOf(Object* object, Class* wanted) {
    if (!isComObject(object)) raise("NotSupportedException", "An object of the program's own cannot be handed to COM.");
    void* const pointer = wanted->isInterface() ? comForCall(object, wanted) : unknownOf(object);
    entry<u32 (COM_CALL *)(void*)>(pointer, 1)(pointer);
    return pointer;
}
void comRelease(void* pointer) { releaseOne(pointer); }

Object* comCreate(Class* cls) {
    Guid id;
    if (!guidOf(cls, id)) raise("NotSupportedException", kept(nameOf(cls) + " has no GUID to be made by."));
    std::string why;
    static void* const library = sys::WINDOWS ? sys::loadLibrary("ole32.dll", &why) : nullptr;
    if (!library) raise("NotSupportedException", "COM classes are those of Windows.");
    using Begin = i32 (COM_CALL *)(void*, u32);
    using Create = i32 (COM_CALL *)(const void*, void*, u32, const void*, void**);
    static const auto begin = reinterpret_cast<Begin>(sys::findSymbol(library, "CoInitializeEx"));
    static const auto create = reinterpret_cast<Create>(sys::findSymbol(library, "CoCreateInstance"));
    if (!begin || !create) raise("NotSupportedException", "COM is not there.");
    // Once for each thread; one that has been told already keeps what it was told.
    static thread_local bool begun = false;
    if (!begun) { begin(nullptr, 2 /* COINIT_APARTMENTTHREADED */); begun = true; }
    void* unknown = nullptr;
    checkResultOfCom(create(&id, nullptr, 0x17 /* CLSCTX_ALL */, &UNKNOWN_ID, &unknown));
    Object* const made = comObjectFor(unknown);
    releaseOne(unknown);
    return made;
}

void addStandInInternals() { addInternals(all, std::size(all)); }

} // namespace clr
