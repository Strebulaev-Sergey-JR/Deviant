// Calls: where arguments go, which method is meant, and which ones are not called at all because
// their code is put in place.
#include <algorithm>

#include "helpers.h"
#include "icalls.h"
#include "import.h"
#include "marshal.h"
#include "written.h"
#include "standin.h"
#include "varargs.h"

namespace clr {

using namespace il;

// ---- Where arguments go

bool isPlain(const Type* type) {
    if (type->byref || !type->cls->valueType) return true;
    if (type->cls->enumType) return true;
    switch (type->el) {
        case El::Struct: case El::Inst: case El::TypedRef: return false;
        default: return true;
    }
}

M memoryOf(const Type* type) {
    if (type->byref || !type->cls->valueType) return M_PTR;
    El el = type->el;
    if (type->cls->enumType) el = enumBase(type->cls) ? type->cls->element->type.el : El::I4;
    switch (el) {
        case El::Bool: case El::U1: return M::U8;
        case El::I1: return M::I8;
        case El::I2: return M::I16;
        case El::Char: case El::U2: return M::U16;
        case El::I4: case El::U4: case El::Void: return M::I32;
        case El::R4: return M::F32;
        case El::R8: return M::F64;
        case El::I8: case El::U8: return M::I64;
        default: return M_PTR;              // native integers and addresses
    }
}

void leavesOf(Class* cls, u32 offset, std::vector<Leaf>& out) {
    if (isPlain(&cls->type)) return out.push_back({offset, memoryOf(&cls->type), isReference(&cls->type)});
    needLayout(cls);
    bool any = false;
    for (const Field& field : cls->fields) {
        if (field.isStatic()) continue;
        any = true;
        const u32 at = offset + field.offset - HEADER;
        if (isPlain(field.type)) out.push_back({at, memoryOf(field.type), isReference(field.type)});
        else leavesOf(field.type->cls, at, out);
    }
    if (!any) out.push_back({offset, M::U8, false});
}

#if CLR_X86

// Everything on the stack, as cdecl has it. See Shape in code.h.
static Passed pass(Type* type, u32& stack) {
    Passed out;
    out.type = type;
    out.count = 1;
    if (isPlain(type)) {
        const M mem = memoryOf(type);
        out.parts[0] = {Place::Stack, 0, mem, stack, 0};
        stack += u32(alignUp(memorySize(mem), 4));
        return out;
    }
    out.how = Passed::Inline;
    const u32 size = sizeOf(type);
    out.parts[0] = {Place::Stack, 0, M::I32, stack, 0, size};
    stack += u32(alignUp(size, 4));
    return out;
}

static Passed passResult(Type* type) {
    Passed out;
    out.type = type;
    if (isPlain(type)) {
        const M mem = memoryOf(type);
        out.count = 1;
        out.parts[0] = {mem >= M::F32 ? Place::Floating : Place::Integer, 0, mem, 0, 0};
        return out;
    }
    const u32 size = sizeOf(type);
    if (size == 1 || size == 2 || size == 4 || size == 8) {
        out.how = Passed::Parts;
        out.count = size == 8 ? 2 : 1;
        out.parts[0] = {Place::Integer, 0, size == 1 ? M::U8 : size == 2 ? M::U16 : M::I32, 0, 0};
        out.parts[1] = {Place::Integer, 1, M::I32, 0, 4};
        return out;
    }
    out.how = Passed::Address;           // count stays 0; parts[0] is the hidden argument
    out.parts[0] = {Place::Stack, 0, M_PTR, 0, 0};
    return out;
}

Shape shapeOf(const Sig* sig, Class* self) {
    Shape shape;
    if (sig->ret->el != El::Void || sig->ret->byref) {
        shape.result = passResult(sig->ret);
        if (shape.result.how == Passed::Address) shape.stack = 4;
    }
    if (sig->hasThis && !sig->explicitThis) shape.arguments.push_back(pass(self ? (self->valueType ? &self->byref : &self->type) : &known.object->type, shape.stack));
    for (Type* const type : sig->params) shape.arguments.push_back(pass(type, shape.stack));
    return shape;
}

#else

static Passed pass(Type* type, u32& integers, u32& floats, u32& stack) {
    Passed out;
    out.type = type;
    const auto onStack = [&](M mem, u32 from) {
        out.parts[out.count++] = {Place::Stack, 0, mem, stack, from};
        stack += 8;
    };
    if (isPlain(type)) {
        const M mem = memoryOf(type);
        if (mem >= M::F32) {
            if (floats < 8) out.parts[out.count++] = {Place::Floating, u8(floats++), mem, 0, 0};
            else onStack(mem, 0);
        } else if (integers < 8) {
            out.parts[out.count++] = {Place::Integer, u8(integers++), mem, 0, 0};
        } else {
            onStack(mem, 0);
        }
        return out;
    }
    std::vector<Leaf> leaves;
    leavesOf(type->cls, 0, leaves);
    const u32 size = sizeOf(type);
    // Up to four numbers of the same real kind travel in registers of their own.
    bool alike = leaves.size() <= 4 && (leaves[0].mem == M::F32 || leaves[0].mem == M::F64);
    for (size_t n = 0; alike && n < leaves.size(); n++) alike = leaves[n].mem == leaves[0].mem && leaves[n].offset == n * memorySize(leaves[0].mem);
    if (alike && size == leaves.size() * memorySize(leaves[0].mem)) {
        out.how = Passed::Parts;
        if (floats + leaves.size() <= 8) {
            for (const Leaf& leaf : leaves) out.parts[out.count++] = {Place::Floating, u8(floats++), leaf.mem, 0, leaf.offset};
        } else {
            floats = 8;
            const u32 start = stack;
            for (const Leaf& leaf : leaves) out.parts[out.count++] = {Place::Stack, 0, leaf.mem, start + leaf.offset, leaf.offset};
            stack = u32(alignUp(start + size, 8));
        }
        return out;
    }
    if (size <= 16) {
        out.how = Passed::Parts;
        const u32 count = (size + 7) / 8;
        if (integers + count <= 8) {
            for (u32 n = 0; n < count; n++) out.parts[out.count++] = {Place::Integer, u8(integers++), M::I64, 0, n * 8};
        } else {
            integers = 8;
            for (u32 n = 0; n < count; n++) onStack(M::I64, n * 8);
        }
        return out;
    }
    out.how = Passed::Address;
    if (integers < 8) out.parts[out.count++] = {Place::Integer, u8(integers++), M::I64, 0, 0};
    else onStack(M::I64, 0);
    return out;
}

Shape shapeOf(const Sig* sig, Class* self) {
    Shape shape;
    u32 integers = 0, floats = 0;
    if (sig->hasThis && !sig->explicitThis) shape.arguments.push_back(pass(self ? (self->valueType ? &self->byref : &self->type) : &known.object->type, integers, floats, shape.stack));
    for (Type* const type : sig->params) shape.arguments.push_back(pass(type, integers, floats, shape.stack));
    if (sig->ret->el != El::Void || sig->ret->byref) {
        u32 a = 0, b = 0, c = 0;
        shape.result = pass(sig->ret, a, b, c);
        if (shape.result.how == Passed::Address) shape.result.count = 0;
    }
    shape.stack = u32(alignUp(shape.stack, 16));
    return shape;
}

#endif

static thread_local std::vector<Method*>* shaped;
ShapesForNow::ShapesForNow() { shaped = new std::vector<Method*>(); }
ShapesForNow::~ShapesForNow() {
    const Guard guard(typeLock);
    for (Method* const method : *shaped) {
        delete static_cast<const Shape*>(method->shape);
        method->shape = nullptr;
    }
    delete shaped;
    shaped = nullptr;
}

const Shape* shapeOf(Method* method) {
    if (method->shape) return static_cast<const Shape*>(method->shape);
    const Guard guard(typeLock);
    if (!method->shape) {
        auto* const shape = new Shape(shapeOf(method->signature(), method->cls));
        std::atomic_thread_fence(std::memory_order_release);
        method->shape = shape;
        if (shaped) shaped->push_back(method);
    }
    return static_cast<const Shape*>(method->shape);
}

bool neverReturns(Method* method) {
    if (method->returns >= 0) return !method->returns;
    Body body;
    bool returns = true;
    if (method->rva && !method->isPInvoke() && !method->isInternal() && !method->isVirtual() && method->cls->image->body(method->rva, body) && body.clauses.empty()) {
        returns = false;
        Instruction ins;
        for (u32 at = 0; at < body.size && read(body.code, body.size, at, ins); at = ins.next) returns |= ins.op == RET || ins.op == JMP;
    }
    method->returns = returns;
    return !returns;
}

// ---- The call itself

void Importer::emitCall(CallInfo* info, const Shape& shape, Type* ret, std::vector<Value>& arguments, Ins* target) {
    Ins* const ins = c.make(Op::Call, K::None, target);
    ins->call = info;
    ins->list = c.newList();
    info->stack = shape.stack;
    const auto give = [&](Ins* value, const Place& at) {
        ins->list->push_back(value);
        info->places.push_back(at);
    };
    for (size_t n = 0; n < arguments.size(); n++) {
        const Passed& passed = shape.arguments[n];
        const Value& value = arguments[n];
        if (passed.how == Passed::Plain) { give(convert(value, passed.type), passed.parts[0]); continue; }
        Ins* const from = addressOf(value);
        if (passed.how == Passed::Address || passed.how == Passed::Inline) { give(from, passed.parts[0]); continue; }
        for (int k = 0; k < passed.count; k++) give(load(passed.parts[k].mem, from, passed.parts[k].from, nullptr, 0), passed.parts[k]);
    }
    const Passed& result = shape.result;
    const bool gives = ret->el != El::Void || ret->byref;
    Slot* slot = nullptr;
    if (gives && result.how != Passed::Plain) slot = temporary(ret);
    // For x64 code the place of a large result is its first argument. On x86 it always is.
    if (gives && result.how == Passed::Address) give(slotAddress(slot), CLR_X86 ? result.parts[0] : Place{Place::Integer, u8(info->how == CallInfo::Foreign ? 0 : 8), M_PTR, 0, 0});
    if (gives && result.how == Passed::Plain) {
        ins->kind = kindOf(result.parts[0].mem);
        info->results.push_back(ins);
        info->resultPlaces.push_back(result.parts[0]);
    }
    place(ins);
    // A method that only throws is rarely called, but what follows the call stays: a mod loader puts
    // another body in such a method's place after its callers are compiled, and then it returns.
    if (!info->returns) now->cold = true;
    if (!gives) return;
    if (result.how == Passed::Plain) {
        Ins* value = ins;
        const M mem = result.parts[0].mem;
        if (!info->managed && mem < M::I32) value = emit(mem == M::I8 ? Op::Sext8 : mem == M::U8 ? Op::Zext8 : mem == M::I16 ? Op::Sext16 : Op::Zext16, K::I32, ins);
        return push(value, ret);
    }
    std::vector<Ins*> parts;
    for (int n = 0; n < result.count; n++) {
        Ins* const part = c.make(Op::Result, kindOf(result.parts[n].mem), ins);
        part->imm = n;
        part->ref = info;
        info->results.push_back(part);
        info->resultPlaces.push_back(result.parts[n]);
        place(part);
        parts.push_back(part);
    }
    for (size_t n = 0; n < parts.size(); n++) store(result.parts[n].mem, slotAddress(slot), result.parts[n].from, parts[n], nullptr, 0);
    push({nullptr, ret, slot});
}

void Importer::call(Method* method, std::vector<Value>& arguments, bool virtually) {
    Sig* const sig = method->signature();
    if (sig->convention == 0xFF) return missingHere();
    CallInfo* const info = c.newCall();
    info->method = method;
    if (method->isInternal() && !virtually) {
        bool foreign = false;
        void* const function = internalFor(method, &foreign);
        info->managed = false;
        if (function && !foreign) {
            info->how = CallInfo::Help;
            info->help = function;
        }
    } else if (method->isPInvoke()) {
        info->managed = true;
    }
    if (virtually) {
        info->how = method->cls->isInterface() ? CallInfo::Interface : CallInfo::Virtual;
        needTable(method->cls);
        // Which method a generic one stands for depends on the object, so that is looked up each time.
        if (method->arguments) {
            Ins* const target = helper(help::virtualEntry, K_PTR, {arguments[0].ins, symbol(SymKind::MethodPtr, method)});
            info->how = CallInfo::Pointer;
            return emitCall(info, *shapeOf(method), sig->ret, arguments, target);
        }
    }
    info->returns = virtually || !neverReturns(method);
    emitCall(info, *shapeOf(method), sig->ret, arguments, nullptr);
}

void Importer::importCall(u32 token, u16 op, Class* with, u32) {
    Method* method = methodFor(*level, token);
    if (!method) return missingHere();
    Sig* const sig = method->signature();
    if (sig->convention == 0xFF || !needLayout(method->cls)) return missingHere();
    needTable(method->cls);
    if (sig->varargs) return callVariable(method, token);
    const size_t count = sig->params.count + (sig->hasThis ? 1 : 0);
    if (stack.size() < count) { unsupported("its stack is empty where something is needed"); return; }
    std::vector<Value> arguments(stack.end() - long(count), stack.end());
    stack.resize(stack.size() - count);
    bool virtually = op == CALLVIRT && method->isVirtual();
    if (with && sig->hasThis) {
        Value& self = arguments[0];
        if (isReference(&with->type)) {
            self = {load(M_PTR, self.ins, 0, nullptr, MAY_BE_NULL), &with->type};
        } else {
            Method* const target = method->isVirtual() ? virtualTarget(with, method) : method;
            if (target && target->cls == with) {
                method = target;
                virtually = false;
                op = CALL;
            } else {
                Value value = loadValue(&with->type, self.ins, 0, nullptr, 0);
                if (with->nullable) {
                    self = {helper(help::boxNullable, K_PTR, {symbol(SymKind::ClassPtr, with), addressOf(value)}), &known.object->type};
                } else {
                    Ins* const boxed = newObject(with);
                    storeValue(&with->type, boxed, HEADER, value, nullptr, FRESH);
                    self = {boxed, &known.object->type};
                    if (target) { method = target; virtually = false; }
                }
            }
        }
    } else if (with && method->isVirtual() && method->cls->isInterface()) {
        // A static method of an interface, as generic code calls it for the type it was made for.
        Method* const target = staticTarget(with, method);
        if (target) {
            if (!needLayout(target->cls)) return missingHere();
            needTable(target->cls);
            method = target;
        }
    }
    if (sig->hasThis && op == CALLVIRT && !method->cls->valueType) {
        Value& self = arguments[0];
        if (virtually) {
            // Which one is meant is often known now.
            Class* const exact = self.ins->exact ? self.ins->exact : isReference(self.type) && (self.type->cls->flags & flag::SEALED_TYPE) && !self.type->cls->isArray() ? self.type->cls : nullptr;
            Method* target = nullptr;
            // In code that is never got to, what is known of an object need not go with what is called.
            if (exact && !exact->isInterface()) {
                if (method->cls->isInterface() || subclassOf(exact, method->cls)) target = virtualTarget(exact, method);
            }
            else if ((method->flags & flag::FINAL) && !method->cls->isInterface()) target = method;
            else if ((method->cls->flags & flag::SEALED_TYPE) && !method->cls->isInterface()) target = method;
            if (target && !target->isAbstract() && !target->cls->valueType) {
                method = target;
                virtually = false;
            }
        }
        if (!virtually && method->special != Special::DelegateInvoke) nullCheck(self.ins);
    }
    if (method->isAbstract() && !virtually) {
        helper(help::raiseMissing, K::None, {symbol(SymKind::Words, const_cast<char*>("System")), symbol(SymKind::Words, const_cast<char*>("EntryPointNotFoundException")), number(K_PTR, 0)}, false);
        return;
    }
    if (method->cls->isArray() && method->special != Special::None) { arrayCall(method, arguments); return; }
    if (method->special == Special::DelegateInvoke) {
        CallInfo* const info = c.newCall();
        info->how = CallInfo::Pointer;
        info->method = method;
        Ins* const target = load(M_PTR, arguments[0].ins, CLR_FIELD(known.delegate, "invoke_impl")->offset, nullptr, MAY_BE_NULL);
        return emitCall(info, *shapeOf(method), method->signature()->ret, arguments, target);
    }
    if (!virtually) {
        if (intrinsic(method, arguments)) return;
        if (failed || !now) return;
        if (tryInline(method, arguments)) return;
        if (failed) return;
    }
    call(method, arguments, virtually);
}

// A method that ends by calling itself starts over in the same frame, so that a recursion which relies
// on that, as F# and some compilers write it, does not run out of stack. False leaves it a plain call.
bool Importer::tailToItself(u32 token, u32 at) {
    Level& own = *level;
    if (own.outer || own.monitor || !c.regions.empty() || own.method->signature()->varargs) return false;
    if (methodFor(own, token) != own.method || stack.size() != own.arguments.size()) return false;
    for (const Argument& argument : own.arguments) if (!argument.slot) return false;
    // Each of them is a value of its own already, so one may take the place of another.
    for (size_t n = 0; n < stack.size(); n++) storeValue(own.arguments[n].type, slotAddress(own.arguments[n].slot), 0, stack[n], nullptr, 0);
    stack.clear();
    for (size_t n = 0; n < own.locals.size(); n++) zero(slotAddress(own.locals[n]), own.localTypes[n]);
    enter(0, at);
    return true;
}

// A call with arguments of any number: those behind the fixed ones are written down with their types,
// and where is said right before the call.
void Importer::callVariable(Method* method, u32 token) {
    Sig* const sig = method->signature();
    // What is handed beyond the fixed arguments stands only at the call.
    Sig* said = nullptr;
    if (token >> 24 == MEMBER_REF && !level->written) {
        const Blob blob = level->image->blob(MEMBER_REF, token & 0xFFFFFF, column::MEMBER_SIGNATURE);
        Reader reader{blob.data, blob.data + blob.size};
        const Guard guard(typeLock);
        said = readSignature(level->image, reader, level->context);
        if (!said) return missingHere();
    }
    const u32 more = said ? said->params.count - said->fixed : 0;
    const size_t count = sig->params.count + (sig->hasThis ? 1 : 0);
    if (stack.size() < count + more) { unsupported("its stack is empty where something is needed"); return; }
    const size_t one = sizeof(Variable);
    Slot* const list = c.newSlot(u32(sizeof(uptr) + (more ? more : 1) * one), 8);
    list->exposed = true;
    store(M_PTR, slotAddress(list), 0, number(K_PTR, more), nullptr, 0);
    for (u32 n = more; n-- > 0;) {
        Type* const type = said->params[said->fixed + n];
        if (!type->byref && type->cls->valueType && !needLayout(type->cls)) return missingHere();
        const Value value = pop();
        Slot* const slot = value.isStruct() ? value.slot : temporary(type);
        slot->exposed = true;
        if (!value.isStruct()) storeValue(type, slotAddress(slot), 0, value, nullptr, 0);
        const i64 at = i64(sizeof(uptr) + n * one);
        store(M_PTR, slotAddress(list), at, symbol(SymKind::TypePtr, type->cls, type->byref), nullptr, 0);
        store(M_PTR, slotAddress(list), at + i64(sizeof(void*)), slotAddress(slot), nullptr, 0);
        store(M_PTR, slotAddress(list), at + 2 * i64(sizeof(void*)), symbol(SymKind::ClassPtr, type->cls), nullptr, 0);
    }
    std::vector<Value> arguments(stack.end() - long(count), stack.end());
    stack.resize(stack.size() - count);
    if (sig->hasThis && !method->cls->valueType) nullCheck(arguments[0].ins);
    helper(handVariables, K::None, {slotAddress(list)});
    // Such methods are hardly ever virtual; if one is, the object decides as for any other.
    call(method, arguments, method->isVirtual() && !(method->flags & flag::FINAL));
}

void Importer::importPointerCall(u32 token) {
    Sig* sig;
    if (level->written) {
        sig = signatureFrom(level->written->object(token));
    } else {
        const Blob blob = level->image->blob(STAND_ALONE_SIG, token & 0xFFFFFF, 0);
        Reader reader{blob.data, blob.data + blob.size};
        const Guard guard(typeLock);
        sig = readSignature(level->image, reader, level->context);
    }
    if (!sig) return missingHere();
    // Everything but the first is a way to call functions of the system.
    const u8 convention = sig->convention & 15;
    if (convention == 5) { unsupported("arguments of any number"); return; }
    Ins* const target = asKind(pop().ins, K_PTR);
    const size_t count = sig->params.count + (sig->hasThis ? 1 : 0);
    if (stack.size() < count) { unsupported("its stack is empty where something is needed"); return; }
    std::vector<Value> arguments(stack.end() - long(count), stack.end());
    stack.resize(stack.size() - count);
    if (convention) {
        importNative(*outsideOf(level->image, sig), sig, arguments, target);
        return;
    }
    CallInfo* const info = c.newCall();
    info->how = CallInfo::Pointer;
    info->managed = false;
    emitCall(info, shapeOf(sig, nullptr), sig->ret, arguments, target);
}

void Importer::importNew(u32 token) {
    Method* method = methodFor(*level, token);
    if (!method) return missingHere();
    Class* const cls = method->cls;
    Sig* const sig = method->signature();
    if (sig->convention == 0xFF || !needLayout(cls) || !needTable(cls)) return missingHere();
    const size_t count = sig->params.count;
    if (stack.size() < count) { unsupported("its stack is empty where something is needed"); return; }
    std::vector<Value> arguments(stack.end() - long(count), stack.end());
    stack.resize(stack.size() - count);
    if (cls->isArray()) { arrayCall(method, arguments); return; }
    // A class that is only described here: the object is made by Windows.
    if ((cls->flags & flag::IMPORT) && !cls->valueType && !cls->delegate && !count) {
        Ins* const made = helper(comCreate, K_PTR, {symbol(SymKind::ClassPtr, cls)});
        made->flags |= NOT_NULL;
        return push(made, &cls->type);
    }
    if (cls->flags & flag::ABSTRACT_TYPE) {
        helper(help::raiseMissing, K::None, {symbol(SymKind::Words, const_cast<char*>("System")), symbol(SymKind::Words, const_cast<char*>("InvalidOperationException")), number(K_PTR, 0)}, false);
        return;
    }
    if (cls == known.string) {
        if (known.mono2) {
            bool foreign = false;
            void* const function = internalFor(method, &foreign);
            if (!function) return missingHere();
            CallInfo* const info = c.newCall();
            info->how = CallInfo::Help;
            info->help = function;
            info->managed = false;
            info->method = method;
            Sig* const made = typeArena.make<Sig>();
            *made = *sig;
            made->ret = &known.string->type;
            made->hasThis = false;
            emitCall(info, shapeOf(made, nullptr), made->ret, arguments, nullptr);
            return;
        }
        // Texts are made by methods that know how long they become.
        needMethods(cls);
        Method* maker = nullptr;
        for (const char* const name : {"Ctor", "CreateString"}) {
            for (Method* const other : cls->methods) {
                if (maker || !same(other->name, name) || other->signature()->params.count != sig->params.count) continue;
                bool alike = true;
                for (u32 n = 0; n < sig->params.count; n++) alike &= sameType(sig->params[n], other->signature()->params[n]);
                if (alike) maker = other;
            }
        }
        if (!maker) return missingHere();
        if (!maker->isStatic()) arguments.insert(arguments.begin(), Value{number(K_PTR, 0), &known.string->type});
        return call(maker, arguments, false);
    }
    if (cls->delegate) {
        Ins* made;
        Ins* const target = arguments[0].ins;
        if (arguments[1].function) made = helper(help::makeDelegate, K_PTR, {symbol(SymKind::ClassPtr, cls), target, symbol(SymKind::MethodPtr, arguments[1].function)});
        else made = helper(help::makeDelegateFrom, K_PTR, {symbol(SymKind::ClassPtr, cls), target, arguments[1].ins});
        made->flags |= NOT_NULL;
        made->exact = cls;
        return push(made, &cls->type);
    }
    if (cls->valueType) {
        Slot* const slot = temporary(&cls->type);
        zero(slotAddress(slot), &cls->type);
        arguments.insert(arguments.begin(), Value{slotAddress(slot), &cls->byref});
        if (!intrinsic(method, arguments) && !failed && now && !tryInline(method, arguments) && !failed) call(method, arguments, false);
        if (!now || failed) return;
        if (isPlain(&cls->type)) return push(loadValue(&cls->type, slotAddress(slot), 0, nullptr, 0));
        return push({nullptr, &cls->type, slot});
    }
    Ins* const object = newObject(cls);
    arguments.insert(arguments.begin(), Value{object, &cls->type});
    if (!intrinsic(method, arguments) && !failed && now && !tryInline(method, arguments) && !failed) call(method, arguments, false);
    if (now && !failed) push(object, &cls->type);
}

// ---- Arrays of several dimensions

bool Importer::arrayCall(Method* method, std::vector<Value>& arguments) {
    Class* const cls = method->cls;
    Class* const element = cls->element;
    if (method->special == Special::ArrayCtor) {
        const u32 count = u32(arguments.size());
        if (cls->type.el == El::SzArray && count == 1) {
            Ins* const array = helper(help::makeArray, K_PTR, {symbol(SymKind::ClassPtr, cls), asKind(arguments[0].ins, K::I64)});
            array->flags |= NOT_NULL;
            array->exact = cls;
            push(array, &cls->type);
            return true;
        }
        Slot* const numbers = c.newSlot(count * 4, 8);
        for (u32 n = 0; n < count; n++) store(M::I32, slotAddress(numbers), n * 4, asKind(arguments[n].ins, K::I32), nullptr, 0);
        Ins* const array = helper(help::makeRanked, K_PTR, {symbol(SymKind::ClassPtr, cls), slotAddress(numbers), number(K::I32, count)});
        array->flags |= NOT_NULL;
        push(array, &cls->type);
        return true;
    }
    const u32 rank = cls->rank;
    const u32 size = sizeOf(&element->type);
    if (method->special == Special::ArrayAddress && isReference(&element->type) && !(element->flags & flag::SEALED_TYPE)) helper(help::checkArray, K::None, {arguments[0].ins, symbol(SymKind::ClassPtr, element)});
    if (method->special == Special::ArraySet && isReference(&element->type)) helper(help::checkElement, K::None, {arguments[0].ins, arguments[rank + 1].ins});
    Ins* at;
    if (cls->type.el == El::SzArray) {
        u8 shift;
        Ins* scaled;
        at = elementAddress(arguments[0], arguments[1], size, false, &shift, &scaled);
    } else {
        // Each index less its lower bound, against the length of its dimension.
        Ins* const array = arguments[0].ins;
        Ins* const bounds = load(M_PTR, array, ARRAY_BOUNDS, &aliasBounds, MAY_BE_NULL);
        bounds->flags |= NOT_NULL;
        Ins* sum = nullptr;
        for (u32 n = 0; n < rank; n++) {
            Ins* const lower = load(M::I32, bounds, n * 8 + 4, &aliasBounds, 0);
            Ins* const length = load(M::I32, bounds, n * 8, &aliasBounds, 0);
            Ins* const index = emit(Op::Sub, K::I32, asKind(arguments[n + 1].ins, K::I32), lower);
            check(Exit::Index, Cond::GeU, index, length);
            sum = sum ? emit(Op::Add, K::I32, emit(Op::Mul, K::I32, sum, length), index) : index;
        }
        at = emit(Op::Add, K_PTR, offset(array, ARRAY_DATA), emit(Op::Mul, K_PTR, asKind(sum, K_PTR, false), number(K_PTR, size)));
    }
    if (!now) return true;
    at->flags |= NOT_NULL;
    if (method->special == Special::ArrayAddress) push(at, &element->byref);
    else if (method->special == Special::ArrayGet) push(loadValue(&element->type, at, 0, nullptr, 0));
    else storeValue(&element->type, at, 0, arguments[rank + 1], nullptr, 0);
    return true;
}

// ---- Putting the code of small methods in place

bool Importer::tryInline(Method* method, std::vector<Value>& arguments) {
    if (method->noInline || method->isInternal() || method->isPInvoke() || method->special != Special::None || !method->rva || notInlined.count(method)) return false;
    if (method->impl & (flag::SYNCHRONIZED | flag::NO_INLINING | flag::NO_OPTIMIZATION | flag::CODE_MASK)) return false;
    if (level->depth >= 8 || method->signature()->varargs || neverReturns(method)) return false;
    for (const Level* at = level; at; at = at->outer) if (at->method == method) return false;
    Level own{};
    own.method = method;
    Body quick;
    if (!method->cls->image->body(method->rva, quick) || !quick.clauses.empty()) return false;
    const bool wanted = method->impl & flag::AGGRESSIVE_INLINING;
    u32 weight = quick.size;
    // Numbers that are known make the code after them smaller, and structs are cheaper in registers.
    for (const Value& argument : arguments) {
        if (argument.isStruct() || (argument.ins->op == Op::SlotAddr)) weight = weight > 12 ? weight - 12 : 0;
        else if (argument.ins->op == Op::Const || argument.ins->exact) weight = weight > 6 ? weight - 6 : 0;
    }
    const u32 most = now->cold ? 16 : wanted ? 400 : level->depth > 3 ? 32 : 72;
    if (weight > most || inlined + quick.size > 3000) return false;
    // Nothing that wants to know who called it, and no memory that lives as long as the method.
    Instruction ins;
    for (u32 at = 0; at < quick.size; at = ins.next) {
        if (!read(quick.code, quick.size, at, ins)) return false;
        if (ins.op == LOCALLOC || ins.op == JMP || ins.op == ARGLIST || ins.op == ENDFINALLY || ins.op == MKREFANY || ins.op == LEAVE || ins.op == LEAVE_S) return false;
        if (ins.op != CALL && ins.op != CALLVIRT && ins.op != NEWOBJ) continue;
        Method* const inner = methodFromToken(method->cls->image, u32(ins.number), contextOf(method));
        if (!inner) return false;
        if (inner->cls->image != known.corlib->image) continue;
        if (same(inner->name, "GetCallingAssembly") || same(inner->name, "GetExecutingAssembly") || same(inner->name, "GetCurrentMethod")) return false;
        for (const Type* const type : inner->signature()->params) if (type->byref && same(type->cls->name, "StackCrawlMark")) return false;
    }
    if (!prepare(own)) return false;
    for (const Type* const type : own.localTypes) if (!type) return false;
    inlined += quick.size;
    Class* const cls = method->cls;
    if ((method->isStatic() || method->isCtor() || cls->valueType) && !(cls->flags & flag::BEFORE_FIELD_INIT)) initClass(cls);
    Sig* const sig = method->signature();
    const Shape& shape = *shapeOf(method);
    own.outer = level;
    own.depth = level->depth + 1;
    own.region = now->region;
    for (size_t n = 0; n < arguments.size(); n++) {
        Argument argument;
        argument.type = shape.arguments[n].type;
        argument.value = arguments[n];
        if (argument.value.isStruct()) {
            argument.slot = argument.value.slot;
        } else if (isPlain(argument.type)) {
            // A small number is cut to its size on its way in.
            Ins* value = convert(argument.value, argument.type);
            const M mem = memoryOf(argument.type);
            if (mem < M::I32) value = emit(mem == M::I8 ? Op::Sext8 : mem == M::U8 ? Op::Zext8 : mem == M::I16 ? Op::Sext16 : Op::Zext16, K::I32, value);
            argument.value.ins = value;
            if (!(n == 0 && sig->hasThis) || !isReference(argument.value.type)) argument.value.type = argument.type;
        }
        own.arguments.push_back(argument);
    }
    const bool gives = sig->ret->el != El::Void || sig->ret->byref;
    if (gives) own.result = temporary(sig->ret);
    own.leave = fresh();
    if (!importBody(own)) {
        failed = true;
        culprit = method;
        return false;
    }
    now = own.leave;
    if (now->before.empty()) {
        now->cold = true;
        unreachable();
        return true;
    }
    if (gives) push(loadValue(sig->ret, slotAddress(own.result), 0, nullptr, 0));
    return true;
}

// ---- Methods whose code is written here because the library has none, or a slower one

bool Importer::intrinsic(Method* method, std::vector<Value>& arguments) {
    Class* const cls = method->cls;
    if (cls->image != known.corlib->image && !same(cls->name, "Unsafe")) return false;
    if (known.core && cls->image == known.corlib->image && coreIntrinsic(method, arguments)) return true;
    const char *const space = cls->space, *const owner = cls->name, *const name = method->name;
    Sig* const sig = method->signature();
    const u32 count = sig->params.count;
    const auto at = [&](size_t n) { return arguments[n].ins; };
    const auto gives = [&](Ins* value) { push(value, sig->ret); return true; };
    // A domain that was made is the object itself, not a stand-in for one elsewhere (see icalls.cpp).
    if (same(space, "System.Runtime.Remoting") && same(owner, "RemotingServices") && same(name, "GetDomainProxy") && count == 1) return gives(at(0));
    // Straight to the object of COM: the class library would go by way of a proxy of its own.
    if (same(space, "System.Runtime.InteropServices") && same(owner, "Marshal") && same(name, "GetObjectForIUnknown") && count == 1)
        return gives(helper(comObjectFor, K_PTR, {at(0)}));
    if (same(space, "System.Runtime.InteropServices") && same(owner, "Marshal") && count == 1 && !sig->hasThis) {
        if (same(name, "IsComObject")) return gives(helper(isComObjectCall, K::I32, {at(0)}));
        if (same(name, "ReleaseComObject")) return gives(helper(releaseComObject, K::I32, {at(0)}));
    }
    if (same(space, "System")) {
        if (same(owner, "Math") || same(owner, "MathF")) {
            if (!count || !isPlain(sig->params[0])) return false;
            const K kind = kindOf(memoryOf(sig->params[0]));
            if (!isFloat(kind) || count != 1) return false;
            Op op = Op::Nop;
            if (same(name, "Sqrt")) op = Op::FSqrt;
            else if (same(name, "Abs")) op = Op::FAbs;
            else if (same(name, "Floor")) op = Op::FFloor;
            else if (same(name, "Ceiling")) op = Op::FCeil;
            else if (same(name, "Truncate")) op = Op::FTrunc;
            else if (same(name, "Round")) op = Op::FRound;
            if (op == Op::Nop) return false;
            return gives(emit(op, kind, asKind(at(0), kind)));
        }
        if (same(owner, "String")) {
            if (same(name, "get_Length")) return gives(load(M::I32, at(0), STRING_LENGTH, &aliasLength, MAY_BE_NULL));
            if (same(name, "get_Chars")) {
                Ins* const index = asKind(at(1), K::I32);
                check(Exit::Index, Cond::GeU, index, load(M::I32, at(0), STRING_LENGTH, &aliasLength, MAY_BE_NULL));
                Ins* const chars = offset(at(0), STRING_CHARS);
                chars->flags |= NOT_NULL;
                Ins* const item = c.make(Op::Load, K::I32, chars, index);
                item->mem = M::U16;
                item->shift = 1;
                item->alias = aliasOf(M::U16);
                return gives(place(item));
            }
            return false;
        }
        if (same(owner, "Array")) {
            if (same(name, "UnsafeMov")) {
                // The same bits as another type.
                Type *const from = sig->params[0], *const to = sig->ret;
                if (isPlain(from) && isPlain(to)) return gives(asKind(at(0), kindOf(memoryOf(to)), memoryOf(from) != M::I32 || from->cls->storage() == El::I4));
                Slot* const slot = temporary(sizeOf(from) > sizeOf(to) ? from : to);
                storeValue(from, slotAddress(slot), 0, arguments[0], nullptr, 0);
                push(loadValue(to, slotAddress(slot), 0, nullptr, 0));
                return true;
            }
            if (!sig->hasThis || !isReference(arguments[0].type)) return false;
            Class* const array = arguments[0].type->cls;
            if (same(name, "get_Length")) return gives(load(M::I32, at(0), ARRAY_LENGTH, &aliasLength, MAY_BE_NULL));
            if (same(name, "get_LongLength")) {
                // The length is as wide as an address.
                Ins* const length = load(M_PTR, at(0), ARRAY_LENGTH, &aliasLength, MAY_BE_NULL);
                return gives(asKind(length, K::I64, false));
            }
            // This is how arrays are read as an IList<T>. The library has looked at the length, and
            // what lies in the array is laid out as a T, whatever kind of array it is.
            if ((same(name, "GetGenericValueImpl") || same(name, "SetGenericValueImpl")) && method->arguments) {
                Type* const type = method->arguments[0];
                const bool gets = name[0] == 'G';
                if (!gets && isReference(type) && (array->type.el != El::SzArray || !(array->element->flags & flag::SEALED_TYPE))) return false;
                u8 shift;
                Ins* scaled;
                Ins* const item = elementAddress(arguments[0], arguments[1], sizeOf(type), false, &shift, &scaled);
                if (!now) return true;
                if (gets) storeValue(type, at(2), 0, loadValue(type, item, 0, nullptr, 0), nullptr, MAY_BE_NULL);
                else storeValue(type, item, 0, loadValue(type, at(2), 0, nullptr, MAY_BE_NULL), nullptr, 0);
                return true;
            }
            if (!array->isArray()) return false;
            if (same(name, "get_Rank") || same(name, "GetRank")) { nullCheck(at(0)); return gives(number(K::I32, array->rank)); }
            if ((same(name, "GetLength") || same(name, "GetUpperBound") || same(name, "GetLowerBound")) && count == 1 && at(1)->op == Op::Const && u64(at(1)->imm) < array->rank) {
                const bool plain = array->type.el == El::SzArray;
                if (plain) {
                    Ins* const length = load(M::I32, at(0), ARRAY_LENGTH, &aliasLength, MAY_BE_NULL);
                    return gives(same(name, "GetLength") ? length : same(name, "GetLowerBound") ? number(K::I32, 0) : emit(Op::Add, K::I32, length, number(K::I32, -1)));
                }
                Ins* const bounds = load(M_PTR, at(0), ARRAY_BOUNDS, &aliasBounds, MAY_BE_NULL);
                bounds->flags |= NOT_NULL;
                Ins* const length = load(M::I32, bounds, at(1)->imm * 8, &aliasBounds, 0);
                if (same(name, "GetLength")) return gives(length);
                Ins* const lower = load(M::I32, bounds, at(1)->imm * 8 + 4, &aliasBounds, 0);
                return gives(same(name, "GetLowerBound") ? lower : emit(Op::Add, K::I32, emit(Op::Add, K::I32, lower, length), number(K::I32, -1)));
            }
            return false;
        }
        if (same(owner, "ByReference`1")) {
            if (method->isCtor()) { storeValue(sig->params[0], at(0), 0, arguments[1], nullptr, MAY_BE_NULL); return true; }
            if (same(name, "get_Value")) { push(loadValue(sig->ret, at(0), 0, nullptr, MAY_BE_NULL)); return true; }
            return false;
        }
        if (same(owner, "Type")) {
            if (same(name, "GetTypeFromHandle") && arguments[0].token) {
                Type* const type = arguments[0].token;
                Ins* const object = symbol(SymKind::TypeObject, type->cls, type->byref);
                object->exact = known.runtimeType;
                return gives(object);
            }
            if ((same(name, "op_Equality") || same(name, "op_Inequality")) && count == 2) return gives(compare(same(name, "op_Equality") ? Cond::Eq : Cond::Ne, at(0), at(1)));
            if (same(name, "get_IsValueType") && at(0)->op == Op::Sym && at(0)->sym == SymKind::TypeObject && !at(0)->imm) return gives(number(K::I32, static_cast<Class*>(at(0)->ref)->valueType));
            return false;
        }
        if (same(owner, "Object")) {
            if (method->isCtor()) return true;
            if (same(name, "GetType") && sig->hasThis) {
                if (at(0)->exact) { Ins* const object = symbol(SymKind::TypeObject, at(0)->exact); return gives(object); }
                Ins* const type = helper(help::typeOf, K_PTR, {at(0)});
                type->flags |= NOT_NULL;
                return gives(type);
            }
            return false;
        }
        if ((same(owner, "IntPtr") || same(owner, "UIntPtr")) && same(name, "get_Size")) return gives(number(K::I32, sizeof(void*)));
        return false;
    }
    if (same(space, "System.Threading")) {
        if (same(owner, "Interlocked")) {
            if (same(name, "MemoryBarrier")) { place(c.make(Op::Fence, K::None)); return true; }
            if (!count || !sig->params[0]->byref) return false;
            Type* const type = &sig->params[0]->cls->type;
            if (!isPlain(type)) return false;
            const M mem = memoryOf(type);
            const K kind = kindOf(mem);
            if (mem != M::I32 && mem != M::I64) return false;
            const auto atomic = [&](Op op, Ins* a, Ins* b) {
                Ins* const ins = c.make(op, kind, at(0), a, b);
                ins->mem = mem;
                if (isReference(type)) ins->flags |= MAY_BE_NULL;
                return place(ins);
            };
            if ((same(name, "Increment") || same(name, "Decrement")) && count == 1) {
                Ins* const by = number(kind, name[0] == 'I' ? 1 : -1);
                return gives(emit(Op::Add, kind, atomic(Op::AtomicAdd, by, nullptr), by));
            }
            if (same(name, "Add") && count == 2) {
                Ins* const by = asKind(at(1), kind);
                return gives(emit(Op::Add, kind, atomic(Op::AtomicAdd, by, nullptr), by));
            }
            if (same(name, "Read") && count == 1) return gives(load(mem, at(0), 0, nullptr, MAY_BE_NULL | ORDERED));
            const bool tells = sig->ret->el != El::Void;
            if (!tells) return false;
            const auto shaded = [&](Ins* before, Ins* value) {
                // The collector has to hear of a reference that was put somewhere.
                if (isReference(type)) helper(help::shadeCopied, K::None, {at(0), number(K_PTR, 0)});
                (void)value;
                return gives(before);
            };
            if (same(name, "Exchange") && count == 2) { Ins* const value = asKind(at(1), kind); return shaded(atomic(Op::AtomicExchange, value, nullptr), value); }
            if (same(name, "CompareExchange") && count == 3) { Ins* const value = asKind(at(1), kind); return shaded(atomic(Op::AtomicCompare, value, asKind(at(2), kind)), value); }
            return false;
        }
        if (same(owner, "Volatile") && count && sig->params[0]->byref && isPlain(&sig->params[0]->cls->type)) {
            Type* const type = &sig->params[0]->cls->type;
            if (same(name, "Read")) { push(loadValue(type, at(0), 0, nullptr, MAY_BE_NULL | ORDERED)); return true; }
            if (same(name, "Write")) { storeValue(type, at(0), 0, arguments[1], nullptr, MAY_BE_NULL | ORDERED); return true; }
            return false;
        }
        if (same(owner, "Thread")) {
            if (same(name, "MemoryBarrier")) { place(c.make(Op::Fence, K::None)); return true; }
            if (count && sig->params[0]->byref && isPlain(&sig->params[0]->cls->type)) {
                Type* const type = &sig->params[0]->cls->type;
                if (same(name, "VolatileRead")) { push(loadValue(type, at(0), 0, nullptr, MAY_BE_NULL | ORDERED)); return true; }
                if (same(name, "VolatileWrite")) { storeValue(type, at(0), 0, arguments[1], nullptr, MAY_BE_NULL | ORDERED); return true; }
            }
        }
        return false;
    }
    if (same(owner, "RuntimeHelpers")) {
        if (same(name, "get_OffsetToStringData")) return gives(number(K::I32, STRING_CHARS));
        if (same(name, "IsReferenceOrContainsReferences")) {
            Class* const type = method->arguments[0]->cls;
            needLayout(type);
            return gives(number(K::I32, isReference(&type->type) || type->hasPointers));
        }
        return false;
    }
    if (same(owner, "JitHelpers")) {
        if (same(name, "UnsafeCast")) return gives(at(0));
        if (same(name, "UnsafeEnumCast")) return gives(asKind(at(0), K::I32));
        if (same(name, "UnsafeEnumCastLong")) return gives(asKind(at(0), K::I64, memoryOf(sig->params[0]) != M::I32 || method->arguments[0]->cls->storage() == El::I4));
        return false;
    }
    if (same(owner, "Unsafe")) {
        const auto scaled = [&](bool less) {
            Ins* const by = emit(Op::Mul, K_PTR, asKind(at(1), K_PTR), number(K_PTR, sizeOf(method->arguments[0])));
            return gives(emit(less ? Op::Sub : Op::Add, K_PTR, asKind(at(0), K_PTR), by));
        };
        if (same(name, "As") || same(name, "AsRef") || same(name, "AsPointer")) return gives(at(0));
        if (same(name, "Add") && method->arguments) return scaled(false);
        if (same(name, "Subtract") && method->arguments) return scaled(true);
        if (same(name, "AddByteOffset")) return gives(emit(Op::Add, K_PTR, at(0), asKind(at(1), K_PTR)));
        if (same(name, "SubtractByteOffset")) return gives(emit(Op::Sub, K_PTR, at(0), asKind(at(1), K_PTR)));
        if (same(name, "ByteOffset")) return gives(emit(Op::Sub, K_PTR, at(1), at(0)));
        if (same(name, "AreSame")) return gives(compare(Cond::Eq, at(0), at(1)));
        if (same(name, "IsAddressGreaterThan")) return gives(compare(Cond::GtU, at(0), at(1)));
        if (same(name, "IsAddressLessThan")) return gives(compare(Cond::LtU, at(0), at(1)));
        if (same(name, "SizeOf")) return gives(number(K::I32, sizeOf(method->arguments[0])));
        if (same(name, "Read") || same(name, "ReadUnaligned")) { push(loadValue(sig->ret, at(0), 0, nullptr, MAY_BE_NULL)); return true; }
        if (same(name, "Write") || same(name, "WriteUnaligned")) { storeValue(sig->params[1], at(0), 0, arguments[1], nullptr, MAY_BE_NULL); return true; }
        if (startsWith(name, "InitBlock") && count == 3) { helper(help::fill, K::None, {at(0), at(1), asKind(at(2), K::I64, false)}); return true; }
        if (startsWith(name, "CopyBlock") && count == 3) { helper(help::copy, K::None, {at(0), at(1), asKind(at(2), K::I64, false)}); return true; }
        return false;
    }
    return false;
}

} // namespace clr
