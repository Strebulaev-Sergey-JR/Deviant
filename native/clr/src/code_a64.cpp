// The pieces of machine code for ARM64. The x86 ones are in stubs_x86.cpp.
#include "a64.h"
#include "allocate.h"
#include "backend.h"
#include "helpers.h"
#include "threads.h"

namespace clr {

Code* generate(Compiler& compiler) {
    compiler.promote();
    compiler.optimize();
    compiler.lower();
    compiler.allocate();
    return compiler.failure.empty() ? compiler.emit() : nullptr;
}

static std::unordered_map<void*, void*> veneers;

static void* place(const Asm& a, u32 frame = 0) { return placePiece(a.words.data(), a.words.size() * 4, frame); }
static i32 distance(const void* to, const void* from) { return i32(static_cast<const u8*>(to) - static_cast<const u8*>(from)); }

void* veneer(void* function) {
    u8* const target = static_cast<u8*>(function);
    if (target >= sys::codeStart() && target < sys::codeEnd()) return function;
    const Guard guard(codeLock);
    void*& known = veneers[function];
    if (known) return known;
    Asm a;
    a.ldrLiteral(X16, 8);
    a.br(X16);
    const u64 to = u64(uintptr_t(function));
    a.put(u32(to));
    a.put(u32(to >> 32));
    return known = place(a);
}

void* behindVeneer(void* veneer) {
    const Guard guard(codeLock);
    for (const auto& [function, place] : veneers) if (place == veneer) return function;
    return nullptr;
}

void settle(u32* words, u8* start, const std::vector<Fix>& fixes, const std::vector<u64>& addresses) {
    for (size_t k = 0; k < fixes.size(); k++) {
        const Fix& fix = fixes[k];
        const u64 to = addresses[k];
        u32& word = words[fix.at / 4];
        const u64 pc = u64(uintptr_t(start)) + fix.at;
        switch (fix.how) {
            case Fix::Page: {
                const i64 pages = i64(to >> 12) - i64(pc >> 12);
                if (pages < -(1 << 20) || pages >= 1 << 20) fatal("an address out of reach: %llx", static_cast<unsigned long long>(to));
                word |= (u32(pages) & 3) << 29 | (u32(pages >> 2) & 0x7FFFF) << 5;
                break;
            }
            case Fix::Low: word |= u32((to & 0xFFF) >> (fix.size ? fix.size - 1 : 0)) << 10; break;
            case Fix::Branch: word |= u32(i64(to - pc) >> 2) & 0x3FFFFFF; break;
            case Fix::Whole: for (u32 n = 0; n < 4; n++) words[fix.at / 4 + n] |= u32(to >> n * 16 & 0xFFFF) << 5; break;
        }
    }
}

void redirect(Method* method, void* code) {
    if (!method->stub) return;
    // The first instruction of the stub becomes a jump, in one piece.
    u32* const word = static_cast<u32*>(method->stub);
    Asm a;
    a.b(distance(code, word));
    std::atomic_ref<u32>(*word).store(a.words[0], std::memory_order_release);
    sys::flushCode(word, 4);
}

void* entryOf(Method* method) {
    if (void* const code = method->code.load(std::memory_order_acquire)) return code;
    const Guard guard(codeLock);
    if (method->stub) return method->stub;
    u8* const at = takeCode(16);
    Asm a;
    a.ldrLiteral(X16, 8);
    a.b(distance(stubs.compile, at + 4));
    memcpy(at, a.words.data(), 8);
    memcpy(at + 8, &method, 8);
    sys::flushCode(at, 16);
    owners[at] = method;
    method->stub = at;
    if (void* const code = method->code.load(std::memory_order_acquire)) redirect(method, code);
    return at;
}

void* unboxingEntryOf(Method* method) {
    if (!method->cls->valueType || method->isStatic()) return entryOf(method);
    void* const entry = entryOf(method);
    const Guard guard(codeLock);
    if (method->unboxing) return method->unboxing;
    u8* const at = takeCode(8);
    Asm a;
    a.addImm(true, 0, 0, 16);
    a.b(distance(entry, at + 4));
    memcpy(at, a.words.data(), 8);
    sys::flushCode(at, 8);
    owners[at] = method;
    return method->unboxing = at;
}

// ---- Interfaces

namespace {
struct Found { Method* asked; void* entry; };
std::unordered_map<u64, std::vector<Found>> dispatch;  // by the place in the table
}

// The first call of a method through an interface: finds it, and from then on a few comparisons do.
static void* resolveInterface(Object* object, Method* method) {
    VTable* const table = object->table;
    Method* const target = virtualTarget(table->cls, method);
    if (!target || target->isAbstract()) raise("EntryPointNotFoundException", kept(nameOf(method) + " in " + nameOf(table->cls)));
    void* const entry = unboxingEntryOf(target);
    const Guard guard(codeLock);
    void** const slot = &table->interfaces()[interfaceSlot(method)];
    auto& known = dispatch[u64(uintptr_t(slot))];
    for (const Found& one : known) if (one.asked == method) return entry;
    known.push_back({method, entry});
    Asm a;
    std::vector<Fix> fixes;
    for (const Found& one : known) {
        // x9 is free: it brought the address to here.
        fixes.push_back({Fix::Page, 0, SymKind::MethodPtr, a.here(), one.asked, 0});
        a.adrp(9, 0);
        fixes.push_back({Fix::Low, 0, SymKind::MethodPtr, a.here(), one.asked, 0});
        a.addImm(true, 9, 9, 0);
        a.cmpReg(true, X17, 9);
        a.bcc(Cc::Ne, 8);
        fixes.push_back({Fix::Branch, 0, SymKind::Raw, a.here(), one.entry, 0});
        a.b(0);
    }
    fixes.push_back({Fix::Branch, 0, SymKind::Raw, a.here(), stubs.resolveInterface, 0});
    a.b(0);
    u8* const at = takeCode(a.words.size() * 4);
    settle(a.words.data(), at, fixes, addressesOf(fixes));
    memcpy(at, a.words.data(), a.words.size() * 4);
    sys::flushCode(at, a.words.size() * 4);
    std::atomic_ref<void*>(*slot).store(at, std::memory_order_release);
    return entry;
}

// ---- Pieces

namespace {

// Everything a call can bring along, and a frame.
constexpr i32 ALL = 160, QUIET = 208;
void saveArguments(Asm& a) {
    a.stp(FP, LR, SP, -ALL, Asm::BEFORE);
    a.movSp(FP, SP);
    for (u8 n = 0; n < 10; n += 2) a.stp(n, u8(n + 1), SP, 16 + n * 8);
    for (u8 n = 0; n < 8; n += 2) a.pair(false, n, u8(n + 1), SP, 96 + n * 8, Asm::OFFSET, true);
}
void restoreArguments(Asm& a) {
    for (u8 n = 0; n < 10; n += 2) a.ldp(n, u8(n + 1), SP, 16 + n * 8);
    for (u8 n = 0; n < 8; n += 2) a.pair(true, n, u8(n + 1), SP, 96 + n * 8, Asm::OFFSET, true);
    a.ldp(FP, LR, SP, ALL, Asm::AFTER);
}
void callOut(Asm& a, void* function) {
    a.mov(true, X16, u64(uintptr_t(function)));
    a.blr(X16);
}

// Rare work inside of compiled code: only x16 and x17 may change.
void* quiet(void* function, bool gives) {
    Asm a;
    a.stp(FP, LR, SP, -QUIET, Asm::BEFORE);
    a.movSp(FP, SP);
    for (u8 n = 0; n < 12; n += 2) a.stp(n, u8(n + 1), SP, 16 + n * 8);
    a.stp(12, 15, SP, 112);
    for (u8 n = 0; n < 8; n += 2) a.pair(false, n, u8(n + 1), SP, 128 + n * 8, Asm::OFFSET, true);
    a.movReg(true, 0, X16);
    a.movReg(true, 1, X17);
    callOut(a, function);
    if (gives) a.movReg(true, X16, 0);
    for (u8 n = 0; n < 12; n += 2) a.ldp(n, u8(n + 1), SP, 16 + n * 8);
    a.ldp(12, 15, SP, 112);
    for (u8 n = 0; n < 8; n += 2) a.pair(true, n, u8(n + 1), SP, 128 + n * 8, Asm::OFFSET, true);
    a.ldp(FP, LR, SP, QUIET, Asm::AFTER);
    a.ret();
    return place(a, QUIET);
}

// What C++ wants to find unchanged when it is called, or calls.
constexpr i32 KEPT = 176;
void saveKept(Asm& a) {
    a.stp(FP, LR, SP, -KEPT, Asm::BEFORE);
    a.movSp(FP, SP);
    a.stp(19, 20, SP, 16);
    a.stp(21, 22, SP, 32);
    a.stp(25, 26, SP, 48);
    a.str(27, SP, 64);
    // An exception passes over code of the system's compiler without giving back what that had
    // saved. In a game these three belong to the x64 side, and nobody here may touch them.
    if (!sys::WINDOWS) {
        a.str(28, SP, 72);
        a.stp(23, 24, SP, 152);
    }
    for (u8 n = 0; n < 8; n += 2) a.pair(false, u8(8 + n), u8(9 + n), SP, 80 + n * 8, Asm::OFFSET, true);
}
void restoreKept(Asm& a) {
    a.movSp(SP, FP);
    a.ldp(19, 20, SP, 16);
    a.ldp(21, 22, SP, 32);
    a.ldp(25, 26, SP, 48);
    a.ldr(27, SP, 64);
    if (!sys::WINDOWS) {
        a.ldr(28, SP, 72);
        a.ldp(23, 24, SP, 152);
    }
    for (u8 n = 0; n < 8; n += 2) a.pair(true, u8(8 + n), u8(9 + n), SP, 80 + n * 8, Asm::OFFSET, true);
    a.ldp(FP, LR, SP, KEPT, Asm::AFTER);
}

void shadeFor(Object* object, u64) { shade(object); }
void shadeRangeFor(void* at, Class* cls) { shadeRange(at, cls, 1); }
void initFor(u64, Class* cls) { runStaticInit(cls); }
Object* allocateFor(u64, VTable* table) { checkEnding(); return help::make(table); }

} // namespace

void makeStubs() {
    startCode();
    {
        Asm a;  // the method in x16
        saveArguments(a);
        a.movReg(true, 0, X16);
        callOut(a, reinterpret_cast<void*>(&compileFor));
        a.movReg(true, X16, 0);
        restoreArguments(a);
        a.br(X16);
        stubs.compile = place(a, ALL);
    }
    {
        Asm a;  // the object in x0, the method in x17
        saveArguments(a);
        a.movReg(true, 1, X17);
        callOut(a, reinterpret_cast<void*>(&resolveInterface));
        a.movReg(true, X16, 0);
        restoreArguments(a);
        a.br(X16);
        stubs.resolveInterface = place(a, ALL);
    }
    {
        Asm a;
        saveKept(a);
        a.str(1, SP, ENTERING);
        a.movReg(true, 19, 1);
        a.movReg(true, X16, 0);
        a.ldr(27, 19, offsetof(Entering, thread));
        a.ldr(9, 19, offsetof(Entering, stackWords));
        a.ldr(10, 19, offsetof(Entering, stack));
        a.put(0xCB296FFF);                                   // sub sp, sp, x9, lsl #3
        const u32 loop = a.here();
        a.cbz(true, false, 9, 20);
        a.addImm(true, 9, 9, -1);
        a.memoryIndexed(3, Asm::LOAD, 11, 10, 9, 3, true);
        a.memoryIndexed(3, Asm::STORE, 11, SP, 9, 3, true);
        a.b(i32(loop) - i32(a.here()));
        for (u8 n = 0; n < 8; n += 2) a.ldp(n, u8(n + 1), 19, i32(offsetof(Entering, whole)) + n * 8);
        a.ldr(8, 19, i64(offsetof(Entering, whole)) + 64);
        for (u8 n = 0; n < 8; n += 2) a.pair(true, n, u8(n + 1), 19, i32(offsetof(Entering, real)) + n * 8, Asm::OFFSET, true);
        a.blr(X16);
        const u32 back = a.here();
        a.ldr(9, FP, ENTERING);
        a.stp(0, 1, 9, offsetof(Entering, wholeResult));
        a.pair(false, 0, 1, 9, offsetof(Entering, realResult), Asm::OFFSET, true);
        a.pair(false, 2, 3, 9, offsetof(Entering, realResult) + 16, Asm::OFFSET, true);
        a.movz(false, 0, 0);
        restoreKept(a);
        a.ret();
        const u32 thrown = a.here();
        a.movz(false, 0, 1);
        restoreKept(a);
        a.ret();
        u8* const at = static_cast<u8*>(place(a, KEPT));
        stubs.invoke = at;
        stubs.invokeReturn = at + back;
        stubs.invokeThrown = at + thrown;
    }
    {
        Asm a;  // handler, frame, stack, exception, thread
        a.movReg(true, X16, 0);
        a.movSp(FP, 1);
        a.movSp(SP, 2);
        a.movReg(true, 0, 3);
        a.movReg(true, 27, 4);
        a.br(X16);
        stubs.resume = place(a);
    }
    {
        Asm a;  // handler, frame, outgoing, exception, handling, thread
        saveKept(a);
        a.movReg(true, 27, 5);
        a.ldr(9, 27, offsetof(Thread, handling));
        a.str(9, 4, offsetof(Handling, before));
        a.str(4, 27, offsetof(Thread, handling));
        a.movReg(true, X16, 0);
        // Its own frame is found again by the handling, whose address the thread keeps.
        a.movSp(9, SP);
        a.str(9, 4, offsetof(Handling, stack));
        a.put(0xCB2263FF);                                   // sub sp, sp, x2
        a.movSp(FP, 1);
        a.movReg(true, 0, 3);
        a.blr(X16);
        const auto end = [&](bool thrown) {
            a.ldr(9, 27, offsetof(Thread, handling));
            a.ldr(10, 9, offsetof(Handling, before));
            a.str(10, 27, offsetof(Thread, handling));
            a.ldr(FP, 9, offsetof(Handling, stack));
            if (thrown) a.movz(false, 0, 0);
            restoreKept(a);
            a.ret();
        };
        end(false);
        const u32 thrown = a.here();
        end(true);
        u8* const at = static_cast<u8*>(place(a, KEPT));
        stubs.callHandler = at;
        stubs.handlerThrown = at + thrown;
    }
    stubs.shade = quiet(reinterpret_cast<void*>(&shadeFor), false);
    stubs.shadeRange = quiet(reinterpret_cast<void*>(&shadeRangeFor), false);
    stubs.init = quiet(reinterpret_cast<void*>(&initFor), false);
    stubs.allocate = quiet(reinterpret_cast<void*>(&allocateFor), true);
    stubs.throwIndex = veneer(reinterpret_cast<void*>(&help::raiseIndex));
    stubs.throwNull = veneer(reinterpret_cast<void*>(&help::raiseNull));
    stubs.throwDivide = veneer(reinterpret_cast<void*>(&help::raiseDivide));
    stubs.throwOverflow = veneer(reinterpret_cast<void*>(&help::raiseOverflow));
}

// ---- Methods that are only a few instructions

void* specialCode(Method* method) {
    if (method->special == Special::DelegateInvoke) {
        Asm a;
        a.ldr(X16, 0, CLR_FIELD(known.delegate, "invoke_impl")->offset);
        a.br(X16);
        return place(a);
    }
    return nullptr;
}

// Calls of a delegate end up here: the object it holds goes first, or everything moves one place.
void* delegateEntry(const Shape& shape, bool shifts) {
    static std::unordered_map<u64, void*> made;
    const u32 method = CLR_FIELD(known.delegate, "method_ptr")->offset, target = CLR_FIELD(known.delegate, "m_target")->offset;
    u32 whole = 0;
    for (const Passed& passed : shape.arguments) for (int n = 0; n < passed.count; n++) {
        if (passed.parts[n].where == Place::Integer) whole = std::max(whole, u32(passed.parts[n].number) + 1);
        if (shifts && passed.parts[n].where == Place::Stack) return nullptr;
    }
    const Guard guard(codeLock);
    void*& known = made[shifts ? whole : 100];
    if (known) return known;
    Asm a;
    a.ldr(X16, 0, method);
    if (shifts) for (u8 n = 1; n < whole; n++) a.movReg(true, u8(n - 1), n);
    else a.ldr(0, 0, target);
    a.br(X16);
    return known = place(a);
}

void* callbackPiece(const void* about, void* handler, void* foreign) {
    Asm a;
    const auto body = [&](void* to, bool x64) {
        a.stp(FP, LR, SP, -176, Asm::BEFORE);
        a.movSp(FP, SP);
        for (u8 n = 0; n < 8; n += 2) a.stp(n, u8(n + 1), SP, 16 + n * 8);
        a.str(8, SP, 80);
        for (u8 n = 0; n < 8; n += 2) a.pair(false, n, u8(n + 1), SP, 96 + n * 8, Asm::OFFSET, true);
        a.mov(true, 0, u64(uintptr_t(about)));
        a.addImm(true, 1, SP, 16);
        a.addImm(true, 2, SP, 96);
        if (x64) a.movReg(true, 3, 4); else a.addImm(true, 3, SP, 176);
        callOut(a, to);
        a.ldr(1, SP, 24);
        for (u8 n = 0; n < 4; n += 2) a.pair(true, n, u8(n + 1), SP, 96 + n * 8, Asm::OFFSET, true);
        a.ldp(FP, LR, SP, 176, Asm::AFTER);
    };
    // The emulator looks right in front of a function for the way from it to the one for x64 code.
    for (int n = 0; n < 4; n++) a.put(0);
    body(handler, false);
    a.ret();
    if (sys::WINDOWS) {
        a.words[3] = (a.here() - 16) | 1;
        // x64 code expects to find all of ten vector registers again.
        a.addImm(true, SP, SP, -160);
        for (u32 n = 0; n < 5; n++) a.put(0xAD0003E0 | n << 16 | (6 + n * 2 + 1) << 10 | (6 + n * 2));   // stp q, q, [sp, #n * 32]
        body(foreign, true);
        a.movReg(true, 8, 0);
        for (u32 n = 0; n < 5; n++) a.put(0xAD4003E0 | n << 16 | (6 + n * 2 + 1) << 10 | (6 + n * 2));   // ldp q, q, [sp, #n * 32]
        a.addImm(true, SP, SP, 160);
        a.mov(true, X16, u64(uintptr_t(sys::foreignReturn())));
        a.br(X16);
    }
    const Guard guard(codeLock);
    u8* const at = static_cast<u8*>(place(a));
    // The way in from x64 code has kept the vector registers above its frame.
    const u32 split = sys::WINDOWS ? ((a.words[3] & ~3u) + 16) : u32(a.words.size() * 4);
    framedPieces.push_back({u64(uintptr_t(at)), split, 176});
    if (sys::WINDOWS) framedPieces.push_back({u64(uintptr_t(at)) + split, u32(a.words.size() * 4) - split, 176 + 160});
    return at + 16;
}

} // namespace clr
