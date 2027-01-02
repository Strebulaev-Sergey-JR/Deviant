// Methods of the library of .NET 5 and later whose code the compiler writes itself: those without a
// body of their own (the ones of Unsafe only throw), and questions about the machine.
#include "core.h"
#include "helpers.h"
#include "import.h"

namespace clr {

namespace {

u8* tableOfObject(Object* object) {
    if (!object) help::raiseNull();
    return core::methodTable(&object->cls()->type);
}

Object* createDefault(Class* cls) {
    if (!needLayout(cls) || !needTable(cls) || !needMethods(cls)) raiseMissing();
    Method* const ctor = constructorOf(cls, {});
    if (!ctor || (cls->flags & (flag::ABSTRACT_TYPE | flag::INTERFACE))) raise("MissingMethodException", kept("No parameterless constructor defined for type '" + nameOf(cls) + "'."));
    Object* const object = newObject(cls);
    invoke(ctor, object, nullptr, nullptr);
    return object;
}

} // namespace

bool Importer::coreIntrinsic(Method* method, std::vector<Value>& arguments) {
    Class* const cls = method->cls;
    const Class* outer = cls;
    while (outer->outer) outer = outer->outer;
    const char *const space = outer->space, *const owner = cls->name, *const name = method->name;
    Sig* const sig = method->signature();
    const auto at = [&](size_t n) { return arguments[n].ins; };
    const auto gives = [&](Ins* value) { push(value, sig->ret); return true; };

    // None of the instructions for vectors or of one processor: the library has its own way round.
    if (startsWith(space, "System.Runtime.Intrinsics") && (same(name, "get_IsSupported") || same(name, "get_IsHardwareAccelerated"))) return gives(number(K::I32, 0));
    if (same(space, "System.Numerics") && same(name, "get_IsHardwareAccelerated")) return gives(number(K::I32, 0));

    // Its body calls itself, which stands for an instruction.
    if (same(space, "System.Threading") && same(owner, "Interlocked") && same(name, "ReadMemoryBarrier")) {
        place(c.make(Op::Fence, K::None));
        return true;
    }
    if (same(space, "System.Runtime.InteropServices") && same(owner, "MemoryMarshal") && same(name, "GetArrayDataReference")) {
        nullCheck(at(0));
        return gives(offset(at(0), ARRAY_DATA));
    }
    if (same(space, "System") && same(owner, "Activator") && same(name, "CreateInstance") && method->arguments && !sig->params.count) {
        Class* const made = method->arguments[0]->cls;
        if (!needLayout(made)) return false;
        if (!made->valueType) return gives(helper(createDefault, K_PTR, {symbol(SymKind::ClassPtr, made)}));
        Slot* const slot = temporary(&made->type);
        zero(slotAddress(slot), &made->type);
        push(loadValue(&made->type, slotAddress(slot), 0, nullptr, 0));
        return true;
    }
    if (same(space, "System.Runtime.CompilerServices") && same(owner, "RuntimeHelpers")) {
        if (same(name, "GetMethodTable")) return gives(helper(tableOfObject, K_PTR, {at(0)}));
        if (same(name, "IsBitwiseEquatable") && method->arguments) {
            Class* const type = method->arguments[0]->cls;
            needLayout(type);
            const El el = type->valueType ? type->storage() : El::Class;
            return gives(number(K::I32, (el >= El::Bool && el <= El::U8) || el == El::I || el == El::U));
        }
        return false;
    }
    if (same(space, "System.Runtime.CompilerServices") && same(owner, "Unsafe")) {
        if (same(name, "NullRef")) return gives(number(K_PTR, 0));
        if (same(name, "IsNullRef")) return gives(compare(Cond::Eq, at(0), number(K_PTR, 0)));
        if (same(name, "SkipInit")) return true;
        if (same(name, "Unbox") && method->arguments) {
            Ins* const inside = unboxAddress(arguments[0], method->arguments[0]->cls);
            return gives(inside);
        }
        if (same(name, "BitCast")) {
            Type *const from = sig->params[0], *const to = sig->ret;
            if (sizeOf(from) != sizeOf(to)) return false;
            Slot* const slot = temporary(from);
            storeValue(from, slotAddress(slot), 0, arguments[0], nullptr, 0);
            push(loadValue(to, slotAddress(slot), 0, nullptr, 0));
            return true;
        }
        return false;
    }
    return false;
}

} // namespace clr
