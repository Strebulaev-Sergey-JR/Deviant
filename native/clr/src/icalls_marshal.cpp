// Marshal: memory outside, texts and structs in it, and functions there.
#include "backend.h"
#include "icalls.h"
#include "marshal.h"
#include "reflection.h"
#include "standin.h"

namespace clr {

namespace {

const NativeLayout& layoutOf(Class* cls) {
    const NativeLayout* const layout = (cls->flags & flag::LAYOUT_MASK) || (cls->valueType && cls->storage() != El::Struct) ? nativeLayoutOf(cls) : nullptr;
    if (!layout) raise("ArgumentException", kept("Type '" + nameOf(cls) + "' cannot be marshaled as an unmanaged structure; no meaningful size or offset can be computed."));
    return *layout;
}
void structOut(Object* object, void* to, bool fresh) {
    Class* const cls = object->cls();
    const NativeLayout& layout = layoutOf(cls);
    const NativeType type{Way::Struct, layout.size, layout.align, cls};
    if (!fresh && !layout.same) releaseNative(type, to);
    if (layout.same) memcpy(to, object->value(), layout.size);
    else toNative(type, to, object->value());
}
void structIn(Object* object, const void* from) {
    Class* const cls = object->cls();
    const NativeLayout& layout = layoutOf(cls);
    if (layout.same) memcpy(object->value(), from, std::min(layout.size, cls->valueSize()));
    else toManaged({Way::Struct, layout.size, layout.align, cls}, object->value(), from);
}
void checkCopy(const Array* array, i32 start, i32 count) {
    if (!array) raiseNull("array");
    if (start < 0 || count < 0 || u64(start) + u64(count) > array->length) raise("ArgumentOutOfRangeException");
}
u8* bstr(const void* chars, size_t count) {
    u8* const made = static_cast<u8*>(sys::allocateNative(8 + count * 2 + 2));
    const u32 bytes = u32(count * 2);
    memset(made, 0, 4);
    memcpy(made + 4, &bytes, 4);
    memcpy(made + 8, chars, bytes);
    memset(made + 8 + bytes, 0, 2);
    return made + 8;
}
void* textOut(const char16* chars, i32 length) {
    if (!chars) return nullptr;
    const std::string text = toUtf8(chars, size_t(length));
    char* const made = static_cast<char*>(sys::allocateNative(text.size() + 1));
    memcpy(made, text.c_str(), text.size() + 1);
    return made;
}
void* allocated(size_t size) {
    void* const made = sys::allocateNative(size);
    if (!made) raise("OutOfMemoryException");
    return made;
}
void* moved(void* from, size_t size) {
    void* const made = sys::reallocateNative(from, size);
    if (!made) raise("OutOfMemoryException");
    return made;
}

// Its functions are stdcall where that is another thing than cdecl, on 32-bit Windows.
#ifdef _WIN32
#define COM __stdcall
#else
#define COM
#endif
// An object of COM begins with its table, whose first three entries are the same for all of them.
template <class F> F ofUnknown(void* object, int entry) {
    if (!object) raiseNull("pUnk");
    return reinterpret_cast<F>((*static_cast<void***>(object))[entry]);
}

const Internal all[] = {
    INTERNAL("System.Runtime.InteropServices.Marshal::QueryInterfaceInternal", (void* object, const void* wanted, void** found) -> i32 { return ofUnknown<i32 (COM *)(void*, const void*, void**)>(object, 0)(object, wanted, found); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::AddRefInternal", (void* object) -> i32 { return ofUnknown<i32 (COM *)(void*)>(object, 1)(object); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::ReleaseInternal", (void* object) -> i32 { return ofUnknown<i32 (COM *)(void*)>(object, 2)(object); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::AllocCoTaskMem", (i32 size) -> void* { return allocated(size_t(size)); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::AllocCoTaskMemSize", (uptr size) -> void* { return allocated(size); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::AllocHGlobal", (iptr size) -> void* { return allocated(size_t(size)); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::FreeCoTaskMem", (void* at) -> void { sys::freeNative(at); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::FreeHGlobal", (void* at) -> void { sys::freeNative(at); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::ReAllocCoTaskMem", (void* at, i32 size) -> void* { return moved(at, size_t(size)); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::ReAllocHGlobal", (void* at, iptr size) -> void* { return moved(at, size_t(size)); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::FreeBSTR", (u8* at) -> void { if (at) sys::freeNative(at - 8); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::BufferToBSTR", (const char16* chars, i32 length) -> void* { return bstr(chars, size_t(length)); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::BufferToBSTR(System.Array,int)", (Array* chars, i32 length) -> void* { return chars ? bstr(chars->data, size_t(length)) : nullptr; }),
    INTERNAL("System.Runtime.InteropServices.Marshal::StringToBSTR", (String* text) -> void* { return text ? bstr(text->chars, size_t(text->length)) : nullptr; }),
    INTERNAL("System.Runtime.InteropServices.Marshal::StringToHGlobalAnsi(string)", (String* text) -> void* { return text ? textOut(text->chars, text->length) : nullptr; }),
    INTERNAL("System.Runtime.InteropServices.Marshal::StringToHGlobalUni(string)", (String* text) -> void* {
        if (!text) return nullptr;
        char16* const made = static_cast<char16*>(allocated((size_t(text->length) + 1) * 2));
        memcpy(made, text->chars, size_t(text->length) * 2);
        made[text->length] = 0;
        return made;
    }),
    INTERNAL("System.Runtime.InteropServices.Marshal::PtrToStringBSTR", (const u8* at) -> Object* {
        if (!at) raiseNull("ptr");
        u32 bytes;
        memcpy(&bytes, at - 4, 4);
        return newString(reinterpret_cast<const char16*>(at), bytes / 2);
    }),
    INTERNAL("System.Runtime.InteropServices.Marshal::copy_to_unmanaged_fixed", (Array* array, i32 start, void* to, i32 count, const void*) -> void {
        checkCopy(array, start, count);
        const u32 size = array->cls()->elementSize;
        memcpy(to, array->data + size_t(start) * size, size_t(count) * size);
    }),
    INTERNAL("System.Runtime.InteropServices.Marshal::copy_from_unmanaged_fixed", (const void* from, i32 start, Array* array, i32 count, const void*) -> void {
        checkCopy(array, start, count);
        const u32 size = array->cls()->elementSize;
        memcpy(array->data + size_t(start) * size, from, size_t(count) * size);
    }),
    INTERNAL("System.Runtime.InteropServices.Marshal::PtrToStringAnsi(intptr)", (const char* at) -> Object* { return at ? newString(std::string_view(at)) : nullptr; }),
    INTERNAL("System.Runtime.InteropServices.Marshal::PtrToStringAnsi(intptr,int)", (const char* at, i32 length) -> Object* { if (!at) raiseNull("ptr"); return newString(std::string_view(at, size_t(length))); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::PtrToStringUni(intptr)", (const char16* at) -> Object* { if (!at) return nullptr; size_t n = 0; while (at[n]) n++; return newString(at, n); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::PtrToStringUni(intptr,int)", (const char16* at, i32 length) -> Object* { if (!at) raiseNull("ptr"); return newString(at, size_t(length)); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::StringToHGlobalAnsi", (const char16* chars, i32 length) -> void* { return textOut(chars, length); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::StringToHGlobalUni", (const char16* chars, i32 length) -> void* {
        if (!chars) return nullptr;
        char16* const made = static_cast<char16*>(allocated((size_t(length) + 1) * 2));
        memcpy(made, chars, size_t(length) * 2);
        made[length] = 0;
        return made;
    }),
    INTERNAL("System.Runtime.InteropServices.Marshal::SizeOf", (Object* type) -> i32 { return i32(layoutOf(typeFrom(type)->cls).size); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::OffsetOf", (Object* type, String* name) -> iptr {
        const std::string wanted = text(name);
        for (const NativeField& field : layoutOf(typeFrom(type)->cls).fields) if (wanted == field.field->name) return iptr(field.at);
        raise("ArgumentException", kept("Field passed in is not a marshaled member of the type " + nameOf(typeFrom(type)->cls)));
    }),
    INTERNAL("System.Runtime.InteropServices.Marshal::StructureToPtr", (Object* object, void* to, bool destroy) -> void {
        if (!object) raiseNull("structure");
        if (!to) raiseNull("ptr");
        structOut(object, to, !destroy);
    }),
    INTERNAL("System.Runtime.InteropServices.Marshal::PtrToStructure(intptr,object)", (const void* from, Object* object) -> void { if (!from) raiseNull("ptr"); if (!object) raiseNull("structure"); structIn(object, from); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::PtrToStructure(intptr,System.Type)", (const void* from, Object* type) -> Object* {
        if (!from) return nullptr;
        Object* const object = newObject(typeFrom(type)->cls);
        structIn(object, from);
        return object;
    }),
    INTERNAL("System.Runtime.InteropServices.Marshal::DestroyStructure", (void* at, Object* type) -> void {
        Class* const cls = typeFrom(type)->cls;
        const NativeLayout& layout = layoutOf(cls);
        if (!layout.same) { releaseNative({Way::Struct, layout.size, layout.align, cls}, at); memset(at, 0, layout.size); }
    }),
    INTERNAL("System.Runtime.InteropServices.Marshal::GetLastWin32Error", () -> i32 { return self()->error; }),
    INTERNAL("System.Runtime.InteropServices.Marshal::SetLastWin32Error", (i32 error) -> void { self()->error = error; }),
    INTERNAL("System.Runtime.InteropServices.Marshal::Prelink", (Object* method) -> void { Method* const m = methodFrom(method); if (m && m->isPInvoke()) resolveNative(m); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::PrelinkAll", (Object* type) -> void {
        Class* const cls = typeFrom(type)->cls;
        needMethods(cls);
        for (Method* const method : cls->methods) if (method->isPInvoke()) resolveNative(method);
    }),
    INTERNAL("System.Runtime.InteropServices.Marshal::UnsafeAddrOfPinnedArrayElement", (Array* array, i32 at) -> void* { return array ? array->data + iptr(at) * array->cls()->elementSize : nullptr; }),
    INTERNAL("System.Runtime.InteropServices.Marshal::GetDelegateForFunctionPointerInternal", (void* function, Object* type) -> Object* { return delegateFor(function, typeFrom(type)->cls); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::GetFunctionPointerForDelegateInternal", (Object* delegate) -> void* { return functionFor(delegate); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::IsComObject", (Object* object) -> bool { return isComObject(object); }),
    INTERNAL("System.Runtime.InteropServices.Marshal::GetHRForException_WinRT", (Object*) -> i32 { return -1; }),

    INTERNAL("Mono.SafeStringMarshal::StringToUtf8", (String* string) -> void* { return string ? textOut(string->chars, string->length) : nullptr; }),
    INTERNAL("Mono.SafeStringMarshal::StringToUtf8_icall", (String** string) -> void* { return *string ? textOut((*string)->chars, (*string)->length) : nullptr; }),
    INTERNAL("Mono.SafeStringMarshal::GFree", (void* at) -> void { sys::freeNative(at); }),
    INTERNAL("Mono.RuntimeGPtrArrayHandle::GPtrArrayFree", (GrowingList* list) -> void { sys::freeNative(list); }),
    INTERNAL("Mono.RuntimeClassHandle::GetTypeFromClass", (Class* cls) -> Type* { return &cls->type; }),

    INTERNAL("System.Delegate::GetVirtualMethod_internal", (Object* delegate) -> Object* {
        Method* const method = methodOf(delegate);
        Object* const target = get<Object*>(delegate, CLR_FIELD(known.delegate, "m_target"));
        if (!method) return nullptr;
        Method* const found = method->isVirtual() && target ? virtualTarget(target->cls(), method) : method;
        return methodObject(found);
    }),
    INTERNAL("System.Delegate::CreateDelegate_internal", (Object* type, Object* target, Object* info, bool) -> Object* {
        Class* const cls = typeFrom(type)->cls;
        Method* method = methodFrom(info);
        if (!needMethods(cls) || !method) raiseMissing();
        Object* const delegate = newObject(cls);
        if (target && method->isVirtual() && !method->isStatic()) if (Method* const found = virtualTarget(target->cls(), method)) method = found;
        setDelegate(delegate, target, method);
        return delegate;
    }),
    INTERNAL("System.Delegate::AllocDelegateLike_internal", (Object* like) -> Object* {
        Object* const delegate = newObject(like->cls());
        makeMulticast(delegate);
        return delegate;
    }),
    // The method's own code, compiled now where that is still to do: a mod writes a jump over its
    // beginning, and every caller has to come by there.
    INTERNAL("System.RuntimeMethodHandle::GetFunctionPointer", (Method* method) -> void* {
        const bool own = !method->isAbstract() && !method->isInternal() && !method->isPInvoke() && !method->isGenericDefinition() &&
            (method->special == Special::Written || method->special == Special::None && method->rva);
        return own ? compileFor(method) : entryOf(method);
    }),
};

} // namespace

void addMarshalInternals() { addInternals(all, std::size(all)); }

} // namespace clr
