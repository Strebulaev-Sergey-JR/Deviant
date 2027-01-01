// The pieces of machine code for x86. See backend.h and code.h.
#include "backend.h"

#if CLR_X86
#include "helpers.h"
#include "threads.h"

namespace clr {

namespace {

// Just the bytes: there are few pieces, and each instruction stands next to what it says.
struct Bytes {
    std::vector<u8> all;
    u32 here() const { return u32(all.size()); }
    Bytes& op(std::initializer_list<u8> bytes) { all.insert(all.end(), bytes); return *this; }
    Bytes& word(u32 value) { for (int n = 0; n < 4; n++) all.push_back(u8(value >> n * 8)); return *this; }
    // mov eax, function; call eax
    Bytes& callOut(void* function) { return op({0xB8}).word(u32(uintptr_t(function))).op({0xFF, 0xD0}); }
};

u8* place(const Bytes& a) { return placePiece(a.all.data(), a.all.size()); }
u32 relative(const void* to, const void* after) { return u32(uintptr_t(to) - uintptr_t(after)); }

// Where an argument lies when a method is entered: behind the return address.
u32 atEntry(const Shape& shape, size_t argument) { return 4 + shape.arguments[argument].parts[0].offset; }

} // namespace

void* veneer(void* function) { return function; }   // a rel32 reaches everything
void* behindVeneer(void*) { return nullptr; }

void settle(u32* words, u8* start, const std::vector<Fix>& fixes, const std::vector<u64>& addresses) {
    u8* const bytes = reinterpret_cast<u8*>(words);
    for (size_t k = 0; k < fixes.size(); k++) {
        const Fix& fix = fixes[k];
        u32 value = u32(addresses[k]);
        if (fix.how == Fix::Branch) value -= u32(uintptr_t(start)) + fix.at + 4;
        else if (fix.how != Fix::Whole) fatal("this address is not for x86");
        memcpy(bytes + fix.at, &value, 4);
    }
}

// A stub is `mov eax, method; jmp compile`, on a multiple of 16. Its first instruction becomes a
// jump by one store of 8 bytes: the others stay, so a thread that is past the mov goes on well.
void redirect(Method* method, void* code) {
    if (!method->stub) return;
    u8* const stub = static_cast<u8*>(method->stub);
    u64 first;
    memcpy(&first, stub, 8);
    u8 bytes[8];
    memcpy(bytes, &first, 8);
    const u32 to = relative(code, stub + 5);
    bytes[0] = 0xE9;
    memcpy(bytes + 1, &to, 4);
    memcpy(&first, bytes, 8);
    __atomic_store_n(reinterpret_cast<u64*>(stub), first, __ATOMIC_SEQ_CST);
    sys::flushCode(stub, 8);
}

void* entryOf(Method* method) {
    if (void* const code = method->code.load(std::memory_order_acquire)) return code;
    const Guard guard(codeLock);
    if (method->stub) return method->stub;
    u8* const at = takeCode(16);
    Bytes a;
    a.op({0xB8}).word(u32(uintptr_t(method)));                      // mov eax, method
    a.op({0xE9}).word(relative(stubs.compile, at + 10));
    a.op({0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC});
    memcpy(at, a.all.data(), 16);
    sys::flushCode(at, 16);
    owners[at] = method;
    method->stub = at;
    if (void* const code = method->code.load(std::memory_order_acquire)) redirect(method, code);
    return at;
}

void* unboxingEntryOf(Method* method) {
    if (!method->cls->valueType || method->isStatic()) return entryOf(method);
    void* const entry = entryOf(method);
    // Where the object lies depends on the result. The shape takes a lock that comes first.
    const u32 object = atEntry(*shapeOf(method), 0);
    const Guard guard(codeLock);
    if (method->unboxing) return method->unboxing;
    u8* const at = takeCode(16);
    Bytes a;
    a.op({0x81, 0x84, 0x24}).word(object).word(HEADER);              // add dword [esp+object], 8
    a.op({0xE9}).word(relative(entry, at + 16));
    memcpy(at, a.all.data(), a.all.size());
    sys::flushCode(at, a.all.size());
    owners[at] = method;
    return method->unboxing = at;
}

// ---- Interfaces

namespace {
struct Found { Method* asked; void* entry; };
std::unordered_map<u64, std::vector<Found>> dispatch;  // by the place in the table
}

// The first call of a method through an interface: finds it, and from then on a few comparisons do.
static void* resolveInterface(Method* method, const u32* arguments) {
    const Shape& shape = *shapeOf(method);
    Object* const object = reinterpret_cast<Object*>(arguments[shape.arguments[0].parts[0].offset / 4]);
    VTable* const table = object->table;
    Method* const target = virtualTarget(table->cls, method);
    if (!target || target->isAbstract()) raise("EntryPointNotFoundException", kept(nameOf(method) + " in " + nameOf(table->cls)));
    void* const entry = unboxingEntryOf(target);
    const Guard guard(codeLock);
    void** const slot = &table->interfaces()[interfaceSlot(method)];
    auto& known = dispatch[u64(uintptr_t(slot))];
    for (const Found& one : known) if (one.asked == method) return entry;
    known.push_back({method, entry});
    Bytes a;
    std::vector<Fix> fixes;
    for (const Found& one : known) {
        a.op({0x3D});                                                // cmp eax, method
        fixes.push_back({Fix::Whole, 0, SymKind::MethodPtr, a.here(), one.asked, 0});
        a.word(0).op({0x0F, 0x84});                                  // je entry
        fixes.push_back({Fix::Branch, 0, SymKind::Raw, a.here(), one.entry, 0});
        a.word(0);
    }
    a.op({0xE9});
    fixes.push_back({Fix::Branch, 0, SymKind::Raw, a.here(), stubs.resolveInterface, 0});
    a.word(0);
    u8* const at = takeCode(a.all.size());
    settle(reinterpret_cast<u32*>(a.all.data()), at, fixes, addressesOf(fixes));
    memcpy(at, a.all.data(), a.all.size());
    sys::flushCode(at, a.all.size());
    std::atomic_ref<void*>(*slot).store(at, std::memory_order_release);
    return entry;
}

// ---- Pieces

namespace {

// Ends a block that callHandler runs, and tells where the stack of callHandler was.
uptr leaveHandler() {
    Thread* const thread = self();
    Handling* const handling = thread->handling;
    thread->handling = handling->before;
    return handling->stack;
}

} // namespace

void makeStubs() {
    startCode();
    {
        Bytes a;  // the method in eax
        a.op({0x55, 0x89, 0xE5, 0x50});                              // push ebp; mov ebp, esp; push eax
        a.callOut(reinterpret_cast<void*>(&compileFor));
        a.op({0xC9, 0xFF, 0xE0});                                    // leave; jmp eax
        stubs.compile = place(a);
    }
    {
        Bytes a;  // the method in eax
        a.op({0x55, 0x89, 0xE5, 0x8D, 0x4D, 0x08, 0x51, 0x50});      // ...; lea ecx, [ebp+8]; push ecx; push eax
        a.callOut(reinterpret_cast<void*>(&resolveInterface));
        a.op({0xC9, 0xFF, 0xE0});
        stubs.resolveInterface = place(a);
    }
    {
        Bytes a;  // int enter(code, entering)
        a.op({0x55, 0x89, 0xE5, 0x53, 0x56, 0x57});                  // push ebp; mov ebp, esp; push ebx, esi, edi
        a.op({0x8B, 0x45, 0x08, 0x8B, 0x55, 0x0C, 0x52});            // eax = code; edx = entering; push edx (ENTERING)
        a.op({0x8B, 0x4A, u8(offsetof(Entering, stackWords))});
        a.op({0x8B, 0x72, u8(offsetof(Entering, stack))});
        // The arguments end up on a multiple of 16, and are pushed one by one, which touches every page.
        a.op({0x8D, 0x1C, 0x8D}).word(0);                            // lea ebx, [ecx*4]
        a.op({0x89, 0xE7, 0x29, 0xDF, 0x83, 0xE7, 0x0F, 0x29, 0xFC});
        a.op({0x85, 0xC9, 0x74, 0x07});                              // test ecx, ecx; jz over
        a.op({0xFF, 0x74, 0x8E, 0xFC, 0x49, 0x75, 0xF9});            // push [esi+ecx*4-4]; dec ecx; jnz
        a.op({0xFF, 0xD0});
        const u32 back = a.here();
        a.op({0x8B, 0x75, u8(ENTERING)});                            // mov esi, [ebp-16]
        a.op({0x89, 0x46, u8(offsetof(Entering, wholeResult))});
        a.op({0x89, 0x56, u8(offsetof(Entering, wholeResult) + 4)});
        a.op({0x83, 0x7E, u8(offsetof(Entering, realBytes)), 0x00, 0x74, 0x03});
        a.op({0xDD, 0x5E, u8(offsetof(Entering, realResult))});      // fstp qword
        const auto end = [&] { a.op({0x8D, 0x65, 0xF4, 0x5F, 0x5E, 0x5B, 0x5D, 0xC3}); };
        a.op({0x31, 0xC0});
        end();
        const u32 thrown = a.here();
        a.op({0xB8}).word(1);
        end();
        u8* const at = place(a);
        stubs.invoke = at;
        stubs.invokeReturn = at + back;
        stubs.invokeThrown = at + thrown;
    }
    {
        Bytes a;  // handler, frame, stack, exception, thread
        a.op({0x8B, 0x4C, 0x24, 0x04});                              // ecx = handler
        a.op({0x8B, 0x6C, 0x24, 0x08});                              // ebp = frame
        a.op({0x8B, 0x54, 0x24, 0x0C});                              // edx = stack
        a.op({0x8B, 0x44, 0x24, 0x10});                              // eax = exception
        a.op({0x0F, 0x77});                                          // emms: what failed may have left st0
        a.op({0x89, 0xD4, 0xFF, 0xE1});                              // mov esp, edx; jmp ecx
        stubs.resume = place(a);
    }
    {
        Bytes a;  // handler, frame, outgoing, exception, handling, thread
        a.op({0x55, 0x89, 0xE5, 0x53, 0x56, 0x57});
        a.op({0x8B, 0x55, 0x1C, 0x52});                              // edx = thread; push edx
        a.op({0x8B, 0x4D, 0x18});                                    // ecx = handling
        a.op({0x8B, 0x82}).word(u32(offsetof(Thread, handling)));
        a.op({0x89, 0x41, u8(offsetof(Handling, before))});
        a.op({0x89, 0x8A}).word(u32(offsetof(Thread, handling)));
        a.op({0x89, 0x61, u8(offsetof(Handling, stack))});
        // Room for the arguments of the block's calls, page by page.
        a.op({0x8B, 0x7D, 0x10});                                    // edi = outgoing
        a.op({0x81, 0xFF}).word(4096).op({0x72, 0x11});
        a.op({0x81, 0xEC}).word(4096).op({0x85, 0x04, 0x24});
        a.op({0x81, 0xEF}).word(4096).op({0xEB, 0xE7});
        a.op({0x29, 0xFC});
        a.op({0x8B, 0x4D, 0x08, 0x8B, 0x45, 0x14});                  // ecx = handler; eax = exception
        a.op({0x8B, 0x6D, 0x0C, 0xFF, 0xD1});                        // ebp = frame; call ecx
        // The handling tells where this frame is: the block need not keep any register.
        const auto end = [&](bool thrown) {
            if (!thrown) a.op({0x50});
            a.callOut(reinterpret_cast<void*>(&leaveHandler));
            if (!thrown) a.op({0x59});
            a.op({0x89, 0xC4, 0x83, 0xC4, 0x04});                    // mov esp, eax; add esp, 4
            if (thrown) a.op({0x31, 0xC0});
            else a.op({0x89, 0xC8});                                 // mov eax, ecx
            a.op({0x5F, 0x5E, 0x5B, 0x5D, 0xC3});
        };
        end(false);
        const u32 thrown = a.here();
        end(true);
        u8* const at = place(a);
        stubs.callHandler = at;
        stubs.handlerThrown = at + thrown;
    }
    stubs.throwIndex = reinterpret_cast<void*>(&help::raiseIndex);
    stubs.throwNull = reinterpret_cast<void*>(&help::raiseNull);
    stubs.throwDivide = reinterpret_cast<void*>(&help::raiseDivide);
    stubs.throwOverflow = reinterpret_cast<void*>(&help::raiseOverflow);
}

// ---- Methods that are only a few instructions

void* specialCode(Method* method) {
    if (method->special != Special::DelegateInvoke) return nullptr;
    const u32 object = atEntry(*shapeOf(method), 0);
    const u32 impl = CLR_FIELD(known.delegate, "invoke_impl")->offset;
    static std::unordered_map<u32, void*> made;
    const Guard guard(codeLock);
    void*& known_ = made[object];
    if (known_) return known_;
    Bytes a;
    a.op({0x8B, 0x84, 0x24}).word(object);                           // mov eax, [esp+object]
    a.op({0xFF, 0xA0}).word(impl);                                   // jmp [eax+invoke_impl]
    return known_ = place(a);
}

// Calls of a delegate end up here: the object it holds goes into its place, or everything behind
// it moves down over it. The caller cleans, so it does not mind what became of the arguments.
void* delegateEntry(const Shape& shape, bool shifts) {
    static std::unordered_map<u64, void*> made;
    const u32 pointer = CLR_FIELD(known.delegate, "method_ptr")->offset, target = CLR_FIELD(known.delegate, "m_target")->offset;
    const u32 object = atEntry(shape, 0);
    const Guard guard(codeLock);
    void*& known_ = made[shifts ? u64(object) << 32 | shape.stack : u64(object)];
    if (known_) return known_;
    Bytes a;
    a.op({0x8B, 0x84, 0x24}).word(object);                           // mov eax, [esp+object]
    if (shifts) {
        for (u32 n = object; n < shape.stack; n += 4) {
            a.op({0x8B, 0x8C, 0x24}).word(n + 4);                    // mov ecx, [esp+n+4]
            a.op({0x89, 0x8C, 0x24}).word(n);
        }
    } else {
        a.op({0x8B, 0x88}).word(target);                             // mov ecx, [eax+m_target]
        a.op({0x89, 0x8C, 0x24}).word(object);
    }
    a.op({0xFF, 0xA0}).word(pointer);                                // jmp [eax+method_ptr]
    return known_ = place(a);
}

// The handler says in the result how many bytes are popped, so one piece does for cdecl and stdcall.
void* callbackPiece(const void* about, void* handler, void*) {
    static_assert(sizeof(CallbackResult) == 24);
    Bytes a;
    a.op({0x55, 0x89, 0xE5, 0x53, 0x56, 0x57});                      // push ebp; mov ebp, esp; push ebx, esi, edi
    a.op({0x83, 0xEC, 0x18, 0x89, 0xE0, 0x50});                      // the result; push its address
    a.op({0x8D, 0x45, 0x08, 0x50});                                  // push the arguments
    a.op({0x68}).word(u32(uintptr_t(about)));
    a.callOut(handler);
    a.op({0x83, 0xC4, 0x0C});
    a.op({0x83, 0x7C, 0x24, u8(offsetof(CallbackResult, realBytes)), 0x00, 0x74, 0x04});
    a.op({0xDD, 0x44, 0x24, u8(offsetof(CallbackResult, real))});    // fld qword
    a.op({0x8B, 0x4C, 0x24, u8(offsetof(CallbackResult, pop))});     // ecx = pop
    a.op({0x8B, 0x04, 0x24, 0x8B, 0x54, 0x24, 0x04});                // eax, edx
    a.op({0x8D, 0x65, 0xF4, 0x5F, 0x5E, 0x5B, 0x5D});
    // The return address goes to where the last argument popped was.
    a.op({0x52, 0x8B, 0x54, 0x24, 0x04, 0x89, 0x54, 0x0C, 0x04, 0x5A, 0x01, 0xCC, 0xC3});
    return place(a);
}

} // namespace clr
#endif
