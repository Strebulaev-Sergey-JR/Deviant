// Memory and threads for an engine that lives beside a 32-bit program.
#include "../../src/gpu.h"
#include "engine.h"

#include <algorithm>
#include <winternl.h>

extern "C" {
NTSYSAPI NTSTATUS NTAPI NtAllocateVirtualMemory(HANDLE, void**, ULONG_PTR, SIZE_T*, ULONG, ULONG);
NTSYSAPI NTSTATUS NTAPI NtCreateThreadEx(HANDLE*, ACCESS_MASK, OBJECT_ATTRIBUTES*, HANDLE, void*, void*, ULONG, ULONG_PTR, SIZE_T, SIZE_T, void*);
}

namespace gd {

// ================ Memory that the game sees too ================

namespace {

// Small pieces come from blocks of 64 KB, each for pieces of one size, and big ones are blocks themselves.
// Only these begin where a block does, since at the beginning of the others is the size of their pieces.
constexpr size_t BLOCK = 64 << 10, HEAD = 64, SMALLEST = 64, LARGEST = 16 << 10;

Mutex piecesLock;
void* freePieces[9];

void* allocateLow(size_t size) {
    // As far up as the program can see.
    static const ULONG_PTR highest = [] {
        SYSTEM_BASIC_INFORMATION program = {};
        constexpr auto OF_THE_PROGRAM = SYSTEM_INFORMATION_CLASS(62);
        NtQuerySystemInformation(OF_THE_PROGRAM, &program, sizeof program, nullptr);
        return program.HighestUserAddress | 0x7FFFFFFF;
    }();
    void* memory = nullptr;
    return NtAllocateVirtualMemory(GetCurrentProcess(), &memory, highest, &size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) ? nullptr : memory;
}

}  // namespace

void* sharedMemory(size_t size) {
    if (size > LARGEST) return allocateLow(size);
    unsigned kind = 0;
    while (SMALLEST << kind < size) kind++;
    const size_t piece = SMALLEST << kind;
    const Guard guard(piecesLock);
    if (!freePieces[kind]) {
        auto block = static_cast<uint8_t*>(allocateLow(BLOCK));
        if (!block) return nullptr;
        *reinterpret_cast<unsigned*>(block) = kind;
        for (size_t at = HEAD; at + piece <= BLOCK; at += piece) *reinterpret_cast<void**>(block + at) = std::exchange(freePieces[kind], block + at);
    }
    return std::exchange(freePieces[kind], *static_cast<void**>(freePieces[kind]));
}

void freeShared(void* memory) {
    if (!memory) return;
    const auto address = reinterpret_cast<uintptr_t>(memory);
    if (address % BLOCK == 0) {
        VirtualFree(memory, 0, MEM_RELEASE);
        return;
    }
    const unsigned kind = *reinterpret_cast<const unsigned*>(address - address % BLOCK);
    const Guard guard(piecesLock);
    *static_cast<void**>(memory) = std::exchange(freePieces[kind], memory);
}

// ================ Threads ================

namespace {

DWORD own = TlsAlloc();

struct About {
    NTSTATUS result;
    void* block;
    void* ids[2];
    ULONG_PTR processors;
    LONG priority, base;
};

struct Beginning {
    DWORD(WINAPI* run)(void*);
    void* with;
};

void WINAPI begin(Beginning* given) {
    const Beginning b = *given;
    delete given;
    split::becomeOwn();
    const DWORD result = b.run(b.with);
    // Its end is no business of the libraries of the program either.
    TerminateThread(GetCurrentThread(), result);
}

struct Stack {
    HANDLE thread;
    void* memory;
};
Mutex stacksLock;
std::vector<Stack> stacks;

}  // namespace

// An ordinary thread of a 32-bit program begins with 32-bit code. This one never runs any, so nothing is
// prepared for that, nor for the program's libraries. The system would also give it but a small stack.
HANDLE startThread(DWORD(WINAPI* run)(void*), void* with, size_t size) {
    size = size ? std::max<size_t>(size, 64 << 10) : 1 << 20;
    const Guard guard(stacksLock);
    std::erase_if(stacks, [](const Stack& s) {
        if (WaitForSingleObject(s.thread, 0) != WAIT_OBJECT_0) return false;
        CloseHandle(s.thread);
        VirtualFree(s.memory, 0, MEM_RELEASE);
        return true;
    });
    void* memory = VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!memory) return nullptr;
    constexpr ULONG SUSPENDED = 1, TELL_NO_LIBRARY = 2, NOT_BY_THE_LOADER = 0x20;
    HANDLE thread = nullptr, kept = nullptr;
    auto beginning = new Beginning{run, with};
    About about = {};
    CONTEXT context = {};
    context.ContextFlags = CONTEXT_FULL;
    if (NtCreateThreadEx(&thread, THREAD_ALL_ACCESS, nullptr, GetCurrentProcess(), reinterpret_cast<void*>(&begin), beginning,
                         SUSPENDED | TELL_NO_LIBRARY | NOT_BY_THE_LOADER, 0, 0, 0, nullptr) ||
        NtQueryInformationThread(thread, ThreadBasicInformation, &about, sizeof about, nullptr) || !GetThreadContext(thread, &context) ||
        !DuplicateHandle(GetCurrentProcess(), thread, GetCurrentProcess(), &kept, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        if (thread) {
            TerminateThread(thread, 0);
            CloseHandle(thread);
        }
        VirtualFree(memory, 0, MEM_RELEASE);
        delete beginning;
        return nullptr;
    }
    auto top = static_cast<uint8_t*>(memory) + size;
    auto block = static_cast<NT_TIB*>(about.block);
    block->StackBase = top;
    block->StackLimit = memory;
    context.Pc = reinterpret_cast<DWORD64>(&begin);
    context.X0 = reinterpret_cast<DWORD64>(beginning);
    context.Sp = reinterpret_cast<DWORD64>(top) - 64;
    context.Fp = context.Lr = 0;
    SetThreadContext(thread, &context);
    ResumeThread(thread);
    stacks.push_back({kept, memory});
    return thread;
}

namespace split {

void becomeOwn() { TlsSetValue(own, reinterpret_cast<void*>(1)); }
bool isOwn() { return TlsGetValue(own) != nullptr; }

}  // namespace split
}  // namespace gd
