#include "front.h"

#include "../../src/com.h"
#include "../../src/log.h"

#include <winternl.h>

namespace gd::split {
namespace {

// ================ Crossing over ================

// The way Windows itself goes from 32-bit code to what lies beneath. What runs the 32-bit code finds the
// arguments behind two addresses on the stack: that of this function and that of whoever called it.
__attribute__((naked)) NTSTATUS WINAPI systemCall(Call) {
    asm volatile(
        "movl %0, %%eax\n\t"
        "calll *%%fs:0xC0\n\t"
        "retl $12"
        :: "i"(SYSTEM_CALL));
}

NTSTATUS call(uint32_t method, const uint32_t* words, uint64_t& result) { return systemCall({method, addressOf(words), addressOf(&result)}); }

// ================ Answering ================

uint32_t callWith(void* function, const uint32_t* a, uint32_t count) {
#define N uint32_t
    switch (count) {
    case 0: return reinterpret_cast<N(WINAPI*)()>(function)();
    case 1: return reinterpret_cast<N(WINAPI*)(N)>(function)(a[0]);
    case 2: return reinterpret_cast<N(WINAPI*)(N, N)>(function)(a[0], a[1]);
    case 3: return reinterpret_cast<N(WINAPI*)(N, N, N)>(function)(a[0], a[1], a[2]);
    case 4: return reinterpret_cast<N(WINAPI*)(N, N, N, N)>(function)(a[0], a[1], a[2], a[3]);
    case 5: return reinterpret_cast<N(WINAPI*)(N, N, N, N, N)>(function)(a[0], a[1], a[2], a[3], a[4]);
    case 6: return reinterpret_cast<N(WINAPI*)(N, N, N, N, N, N)>(function)(a[0], a[1], a[2], a[3], a[4], a[5]);
    case 7: return reinterpret_cast<N(WINAPI*)(N, N, N, N, N, N, N)>(function)(a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
    }
#undef N
    return 0;
}

NTSTATUS WINAPI answer(void* arguments, ULONG) {
    static void* const functions[] = {
#define X(name) reinterpret_cast<void*>(&::name),
        GD_ASKED(X)
#undef X
    };
    Question& q = *at<Question>(*static_cast<const uint32_t*>(arguments));
    q.answer = q.function < std::size(functions) ? callWith(functions[q.function], q.arguments, q.count) : 0;
    return 0;
}
uint32_t answerer;

// ================ What is kept ================

struct Kept {
    GUID name;
    IUnknown* object;
    uint32_t next;
};
Mutex keptLock;

Kept* takeKept(Front* self) {
    if (!self->extra) return nullptr;
    const Guard guard(keptLock);
    return at<Kept>(std::exchange(self->extra, 0));
}

void drop(Kept* all) {
    while (all) {
        Kept* one = all;
        all = at<Kept>(one->next);
        one->object->Release();
        delete one;
    }
}

bool ending() {
    using Ending = BOOLEAN(WINAPI*)();
    static const auto ending = reinterpret_cast<Ending>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress")));
    return ending && ending();
}

// With all that is kept with its parts.
void dropKept(Front* self) {
    drop(takeKept(self));
    if (self->copy) free(at<void>(std::exchange(self->copy, 0)));
    for (uint32_t part = self->inside; part; part = at<Front>(part)->sibling) dropKept(at<Front>(part));
}

Front& rootOf(Front* self) {
    while (self->owner) self = at<Front>(self->owner);
    return *self;
}

}  // namespace

bool connected() {
    static const bool there = [] {
        using Machines = WINBOOL(WINAPI*)(HANDLE, USHORT*, USHORT*);
        const auto machines = reinterpret_cast<Machines>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2")));
        USHORT program = 0, processor = 0;
        if (!machines || !machines(GetCurrentProcess(), &program, &processor) || processor != IMAGE_FILE_MACHINE_ARM64) return false;
        answerer = addressOf(reinterpret_cast<void*>(&answer));
        Connect c = {VERSION, addressOf(&answerer), {}, 0};
        fillTables(c.methods);
        if (misplaced) {
            log("drawn within the game: a list of methods is out of order");
            return false;
        }
        // The engine tries all it needs before any game gets an object of it; a fault there comes back
        // as a status, and the game draws within itself.
        const HWND window = CreateWindowExW(0, L"STATIC", nullptr, WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, nullptr, nullptr);
        if (!window) return false;
        c.window = addressOf(window);
        const uint32_t words[] = {addressOf(&c)};
        uint64_t result = 0;
        const NTSTATUS status = call(CONNECT, words, result);
        DestroyWindow(window);
        log(!status && result ? "drawn by code of the phone's own processor" : "drawn within the game (%#lx)", status);
        if (status || !result) return false;
        // The engine keeps where the methods and the answers are, whatever the game does with this library.
        HMODULE self;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<const wchar_t*>(&answerer), &self);
        return true;
    }();
    return there;
}

uint64_t cross(uint32_t method, const uint32_t* words) {
    uint64_t result = 0;
    if (const NTSTATUS status = call(method, words, result)) {
        // Windows catches a fault of the engine's and comes back with it. What the engine had locked stays
        // so, and a failure is no address: the program ends rather than hang or go wrong later.
        log("the engine failed in call %u (%#lx): the program ends", method, status);
        TerminateProcess(GetCurrentProcess(), UINT(status));
        return 0;
    }
    return result;
}

uint64_t memoryInUse() { return cross(MEMORY_IN_USE, nullptr); }

void empty(Line& line) {
    const uint32_t words[] = {addressOf(&line)};
    cross(EMPTY, words);
}

// ================ What all have ================

ULONG STDMETHODCALLTYPE hold(Front* self) { return (rootOf(self).refs.fetch_add(1) + 1) & ~TO_GO; }

ULONG STDMETHODCALLTYPE release(Front* self) {
    Front& root = rootOf(self);
    uint32_t refs = root.refs.load(), then;
    do {
        if (!(refs & ~TO_GO)) return 0;  // some games let go once too often
        then = refs - 1;
        if (!(then & ~TO_GO)) then |= TO_GO;
    } while (!root.refs.compare_exchange_weak(refs, then));
    // Somebody else may have seen to it before the game got it once more.
    if (then != TO_GO || (refs & TO_GO)) return then & ~TO_GO;
    // The threads of the engine are gone already when a program ends.
    if (ending()) return 0;
    dropKept(&root);
    Line* line = at<Line>(root.line);
    // A command that waits may name it, so it goes after that.
    if (!goesAtOnce(Family(root.family)) && line && line->used.load(std::memory_order_acquire)) {
        const uint32_t address = addressOf(&root);
        root.next = line->released.load();
        while (!line->released.compare_exchange_weak(root.next, address)) {}
        return 0;
    }
    const uint32_t words[] = {addressOf(&root)};
    cross(LET_GO_OF, words);
    return 0;
}

void keep(Front* self, REFGUID name, IUnknown* object) {
    if (object) object->AddRef();
    Kept* old = nullptr;
    {
        const Guard guard(keptLock);
        for (uint32_t* link = &self->extra; *link;) {
            Kept* one = at<Kept>(*link);
            if (one->name == name) {
                *link = one->next;
                one->next = addressOf(std::exchange(old, one));
            } else {
                link = &one->next;
            }
        }
        if (object) self->extra = addressOf(new Kept{name, object, self->extra});
    }
    drop(old);
}

IUnknown* kept(Front* self, REFGUID name) {
    if (!self->extra) return nullptr;
    const Guard guard(keptLock);
    for (Kept* one = at<Kept>(self->extra); one; one = at<Kept>(one->next))
        if (one->name == name) return referenced(one->object);
    return nullptr;
}

}  // namespace gd::split
